#!/usr/bin/env python3
"""Integration tests for SDK conformance, profile, and smoke CLIs (D00 T01 s9).

Exercises public CLIs from a distinct third working directory (neither the SDK
root nor the consumer fixture root), validating conformance.json loading,
junction containment, owner resolution, dist_dir scanning, budgets, repair
clauses, --repro-check, --list-tools, Debug/Release flavor selection, and
declared surface enforcement.
"""

from __future__ import annotations

import hashlib
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SDK_ROOT = Path(__file__).resolve().parent.parent.parent
CONFORMANCE_SCRIPT = SDK_ROOT / "scripts" / "conformance-check.py"
PROFILE_SCRIPT = SDK_ROOT / "scripts" / "profile-check.py"
SMOKE_SCRIPT = SDK_ROOT / "scripts" / "smoke-run.py"
LIB_DIR = SDK_ROOT / "scripts" / "lib"

if str(LIB_DIR) not in sys.path:
    sys.path.insert(0, str(LIB_DIR))

import conformance_config as cc


def _load_module(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


_CONF_MOD = _load_module("sdk_conformance_check_for_tests", CONFORMANCE_SCRIPT)


def _kill_tree(pid: int) -> None:
    subprocess.run(
        ["taskkill", "/F", "/T", "/PID", str(pid)],
        capture_output=True,
        creationflags=subprocess.CREATE_NO_WINDOW,
    )


def _run_py(script: Path, args: list[str], cwd: Path, env: dict[str, str] | None = None):
    creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    proc = subprocess.Popen(
        [sys.executable, str(script), *args],
        cwd=cwd,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        env=env,
        creationflags=creationflags,
    )
    try:
        stdout, stderr = proc.communicate(timeout=60)
    except subprocess.TimeoutExpired:
        _kill_tree(proc.pid)
        proc.communicate()
        raise
    return subprocess.CompletedProcess(proc.args, proc.returncode, stdout, stderr)


def _configure_cmake_tree(
    src_dir: Path,
    build_dir: Path,
    build_type: str = "Release",
    extra_args: list[str] | tuple[str, ...] = (),
) -> None:
    cmake_exe = SDK_ROOT / "reskit" / "cmake" / "bin" / "cmake.exe"
    ninja_exe = SDK_ROOT / "reskit" / "ninja" / "ninja.exe"
    cxx_exe = SDK_ROOT / "reskit" / "llvm-mingw" / "bin" / "clang++.exe"
    cmd = [
        str(cmake_exe),
        "-S",
        str(src_dir),
        "-B",
        str(build_dir),
        "-G",
        "Ninja",
        f"-DCMAKE_MAKE_PROGRAM={ninja_exe.as_posix()}",
        f"-DCMAKE_CXX_COMPILER={cxx_exe.as_posix()}",
        "-DCMAKE_CXX_COMPILER_WORKS=1",
        f"-DCMAKE_BUILD_TYPE={build_type}",
        *extra_args,
    ]
    creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    proc = subprocess.run(cmd, cwd=src_dir, capture_output=True, text=True, creationflags=creationflags)
    if proc.returncode != 0:
        raise AssertionError(f"cmake configure failed:\n{proc.stdout}\n{proc.stderr}")


_HARDENED_PE_CACHE: bytes | None = None


def _hardened_pe_bytes() -> bytes:
    """Build a minimal real hardened PE once per process so C34 passes on synthetic consumers."""
    global _HARDENED_PE_CACHE
    if _HARDENED_PE_CACHE is not None:
        return _HARDENED_PE_CACHE
    clang = Path(__file__).resolve().parents[2] / "reskit" / "llvm-mingw" / "bin" / "clang++.exe"
    if not clang.is_file():
        raise AssertionError(f"pinned compiler missing for hardened stub PE fixture: {clang}")
    creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    with tempfile.TemporaryDirectory(prefix="resolute-hardened-pe-") as td:
        tmp = Path(td)
        src = tmp / "stub.cpp"
        out = tmp / "stub.exe"
        src.write_text("int main() { return 0; }\n", encoding="utf-8")
        proc = subprocess.Popen(
            [str(clang), "-O2", "-mguard=cf", "-Wl,-Xlink=-cetcompat", str(src), "-o", str(out)],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            creationflags=creationflags,
        )
        try:
            stdout, stderr = proc.communicate(timeout=60)
        except subprocess.TimeoutExpired:
            _kill_tree(proc.pid)
            proc.communicate()
            raise AssertionError(f"timed out linking hardened stub PE with {clang}")
        if proc.returncode != 0 or not out.is_file():
            raise AssertionError(f"failed to link hardened stub PE:\n{stdout}\n{stderr}")
        _HARDENED_PE_CACHE = out.read_bytes()
    return _HARDENED_PE_CACHE


def _make_consumer_fixture(
    root: Path,
    *,
    tool_name: str = "WidgetTool",
    kind: str = "universal",
    budget: int = 10 * 1024 * 1024,
    exe_rel: str = "build/release/bin/WidgetTool.exe",
    debug_exe_rel: str = "build/debug/bin/WidgetTool.exe",
    dist_dir_rel: str = "build/release/bin",
    about_present: bool = False,
    build_command: list[str] | None = None,
    configure_cmake: bool = True,
) -> tuple[Path, Path]:
    """Create a complete, valid standalone consumer repo and bound tidy evidence."""
    (root / "src").mkdir(parents=True, exist_ok=True)
    (root / "src" / "main.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
    (root / "CMakeLists.txt").write_text(
        f"cmake_minimum_required(VERSION 3.25)\n"
        f"project({tool_name} LANGUAGES CXX)\n"
        f"add_executable({tool_name} WIN32 src/main.cpp)\n",
        encoding="utf-8",
    )
    (root / "todo").mkdir(parents=True, exist_ok=True)
    (root / "todo" / ".tidy-baseline").write_text(
        f"count: 0\ntarget {tool_name}: 0\n", encoding="utf-8"
    )
    exe_bytes = _hardened_pe_bytes()
    exe_path = root / exe_rel
    exe_path.parent.mkdir(parents=True, exist_ok=True)
    exe_path.write_bytes(exe_bytes)
    debug_exe_path = root / debug_exe_rel
    debug_exe_path.parent.mkdir(parents=True, exist_ok=True)
    debug_exe_path.write_bytes(exe_bytes)

    (root / "build" / "release").mkdir(parents=True, exist_ok=True)
    if configure_cmake:
        _configure_cmake_tree(root, root / "build" / "release", build_type="Release")
    compdb = root / "build" / "release" / "compile_commands.json"
    compdb.write_text("[]", encoding="utf-8")

    manifest: dict[str, object] = {
        "schema_version": 1,
        "tools": {
            tool_name: {
                "target": tool_name,
                "source_dir": "src",
                "exe": exe_rel,
                "debug_exe": debug_exe_rel,
                "dist_dir": dist_dir_rel,
                "kind": kind,
                "budget": budget,
                "tidy_target": tool_name,
                "shipped": [exe_rel],
                "surfaces": {
                    "about": {"present": about_present, **({"command_id": 4001} if about_present else {})},
                    "preferences": {"present": False},
                },
            }
        },
        "cmake_lists": ["CMakeLists.txt"],
    }
    if build_command is not None:
        manifest["build_command"] = build_command
    (root / "conformance.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")

    tidy_log = root / "tidy.log"
    tidy_log.write_text("", encoding="utf-8")
    ratchet = _CONF_MOD.load_ratchet(root)
    inputs_hash = ratchet.input_manifest(root)
    tidy_result = root / "tidy-result.json"
    tidy_result.write_text(
        json.dumps(
            {
                "count": 0,
                "targets": {tool_name: 0},
                "baseline_count": 0,
                "baseline_targets": {tool_name: 0},
                "tus": 1,
                "log_sha256": hashlib.sha256(tidy_log.read_bytes()).hexdigest(),
                "baseline_sha256": hashlib.sha256(
                    (root / "todo" / ".tidy-baseline").read_bytes()
                ).hexdigest(),
                "artifacts": {
                    exe_rel: hashlib.sha256(exe_path.read_bytes()).hexdigest(),
                },
                "inputs_sha256": inputs_hash,
                "build_inputs_sha256": inputs_hash,
                "build_config": "Release",
                "build_targets": [tool_name],
                "compile_dbs": {
                    "build/release/compile_commands.json": hashlib.sha256(
                        compdb.read_bytes()
                    ).hexdigest(),
                },
            }
        ),
        encoding="utf-8",
    )
    return tidy_log, tidy_result


class ConformanceConfigTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="resolute-conf-test-"))
        self.third_cwd = self.tmp / "third-cwd"
        self.third_cwd.mkdir()

    def tearDown(self) -> None:
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_missing_and_malformed_manifests_refused(self) -> None:
        empty = self.tmp / "empty"
        empty.mkdir()
        r = _run_py(CONFORMANCE_SCRIPT, ["--root", str(empty)], cwd=self.third_cwd)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("conformance.json", r.stdout + r.stderr)

        bad_json = self.tmp / "bad-json"
        bad_json.mkdir()
        (bad_json / "conformance.json").write_text("{not json", encoding="utf-8")
        r = _run_py(CONFORMANCE_SCRIPT, ["--root", str(bad_json)], cwd=self.third_cwd)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("malformed JSON", r.stdout + r.stderr)

        utf16_dir = self.tmp / "utf16-manifest"
        utf16_dir.mkdir()
        (utf16_dir / "conformance.json").write_bytes('{"schema_version":1,"tools":{}}'.encode("utf-16"))
        for script in (CONFORMANCE_SCRIPT, SMOKE_SCRIPT):
            r_u16 = _run_py(script, ["--root", str(utf16_dir)], cwd=self.third_cwd)
            self.assertNotEqual(r_u16.returncode, 0)
            combined = r_u16.stdout + r_u16.stderr
            self.assertIn("UTF-8", combined)
            self.assertNotIn("Traceback", combined)

    def test_stale_dist_dir_and_missing_preferences_command_id_refused(self) -> None:
        base_tool = {
            "target": "T",
            "source_dir": "src",
            "exe": "build/release/bin/T.exe",
            "debug_exe": "build/debug/bin/T.exe",
            "dist_dir": "old-dist",
            "kind": "universal",
            "budget": 1024,
            "tidy_target": "T",
            "shipped": ["build/release/bin/T.exe"],
            "surfaces": {"about": {"present": False}, "preferences": {"present": False}},
        }
        d1 = self.tmp / "stale-dist"
        d1.mkdir()
        (d1 / "conformance.json").write_text(json.dumps({"schema_version": 1, "tools": {"T": base_tool}}), encoding="utf-8")
        with self.assertRaises(cc.ConfigError) as cm1:
            cc.load_conformance_config(d1)
        self.assertIn("does not cover shipped path", str(cm1.exception))

        d2 = self.tmp / "pref-no-cmd"
        d2.mkdir()
        pref_tool = {
            **base_tool,
            "dist_dir": "build/release/bin",
            "surfaces": {"about": {"present": False}, "preferences": {"present": True}},
        }
        (d2 / "conformance.json").write_text(json.dumps({"schema_version": 1, "tools": {"T": pref_tool}}), encoding="utf-8")
        with self.assertRaises(cc.ConfigError) as cm2:
            cc.load_conformance_config(d2)
        self.assertIn("command_id is required", str(cm2.exception))

    def test_unsupported_version_empty_duplicate_and_unsafe_tool_names_refused(self) -> None:
        base_tool = {
            "target": "T",
            "source_dir": "src",
            "exe": "dist/T.exe",
            "debug_exe": "dist-dbg/T.exe",
            "dist_dir": "dist",
            "kind": "universal",
            "budget": 1024,
            "tidy_target": "T",
            "shipped": ["dist/T.exe"],
            "surfaces": {"about": {"present": False}, "preferences": {"present": False}},
        }
        cases = [
            ("schema_version", {"schema_version": 2, "tools": {"T": base_tool}}),
            ("non-empty", {"schema_version": 1, "tools": {}}),
            ("duplicate tool name", {"schema_version": 1, "tools": {"Foo": base_tool, "foo": base_tool}}),
            ("unsafe tool name", {"schema_version": 1, "tools": {"../Evil": base_tool}}),
            ("reserved Windows device name", {"schema_version": 1, "tools": {"CON": base_tool}}),
            ("kind", {"schema_version": 1, "tools": {"T": {**base_tool, "kind": ["universal"]}}}),
            ("kind", {"schema_version": 1, "tools": {"T": {**base_tool, "kind": {"v": "universal"}}}}),
        ]
        for idx, (needle, payload) in enumerate(cases):
            d = self.tmp / f"case-{idx}"
            d.mkdir()
            (d / "conformance.json").write_text(json.dumps(payload), encoding="utf-8")
            with self.assertRaises(cc.ConfigError, msg=f"expected refusal for {needle}") as cm:
                cc.load_conformance_config(d)
            self.assertIn(needle, str(cm.exception))

    def test_junction_escape_refused_and_outside_sentinel_survives(self) -> None:
        outside = self.tmp / "outside-secret"
        outside.mkdir()
        sentinel = outside / "sentinel.txt"
        sentinel.write_text("DO-NOT-TOUCH", encoding="utf-8")

        consumer = self.tmp / "consumer-junction"
        consumer.mkdir()
        link = consumer / "escape"
        creationflags = subprocess.CREATE_NO_WINDOW
        mk = subprocess.run(
            ["cmd", "/c", "mklink", "/J", str(link), str(outside)],
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(mk.returncode, 0, mk.stdout + mk.stderr)
        try:
            payload = {
                "schema_version": 1,
                "tools": {
                    "Sneaky": {
                        "target": "Sneaky",
                        "source_dir": "escape",
                        "exe": "escape/Sneaky.exe",
                        "debug_exe": "escape/SneakyDbg.exe",
                        "dist_dir": "escape",
                        "kind": "universal",
                        "budget": 1024,
                        "tidy_target": "Sneaky",
                        "shipped": ["escape/Sneaky.exe"],
                        "surfaces": {"about": {"present": False}, "preferences": {"present": False}},
                    }
                },
            }
            (consumer / "conformance.json").write_text(json.dumps(payload), encoding="utf-8")
            r = _run_py(CONFORMANCE_SCRIPT, ["--root", str(consumer)], cwd=self.third_cwd)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("escapes consumer root", r.stdout + r.stderr)
            self.assertTrue(sentinel.is_file())
            self.assertEqual(sentinel.read_text(encoding="utf-8"), "DO-NOT-TOUCH")
        finally:
            if link.exists():
                os.rmdir(link)


class ConformanceCliTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="resolute-cli-test-"))
        self.third_cwd = self.tmp / "third-cwd"
        self.third_cwd.mkdir()

    def tearDown(self) -> None:
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_single_tool_consumer_passes_from_third_cwd_and_default_cwd(self) -> None:
        consumer = self.tmp / "widget"
        tidy_log, tidy_result = _make_consumer_fixture(consumer)

        r_explicit = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(consumer), "--tidy-log", str(tidy_log), "--tidy-result", str(tidy_result)],
            cwd=self.third_cwd,
        )
        self.assertEqual(r_explicit.returncode, 0, r_explicit.stdout + r_explicit.stderr)
        self.assertIn("| C23 | D07 T01", r_explicit.stdout)
        self.assertIn("| C24 | D00 T01", r_explicit.stdout)

        r_default = _run_py(
            CONFORMANCE_SCRIPT,
            ["--tidy-log", str(tidy_log), "--tidy-result", str(tidy_result)],
            cwd=consumer,
        )
        self.assertEqual(r_default.returncode, 0, r_default.stdout + r_default.stderr)

    def test_over_budget_and_undeclared_dist_sibling_refused(self) -> None:
        consumer = self.tmp / "over-budget"
        tidy_log, tidy_result = _make_consumer_fixture(consumer, budget=10)
        r = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(consumer), "--tidy-log", str(tidy_log), "--tidy-result", str(tidy_result)],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("above its budget 10", r.stdout)

        consumer2 = self.tmp / "stray-sibling"
        tidy_log2, tidy_result2 = _make_consumer_fixture(consumer2)
        (consumer2 / "build" / "release" / "bin" / "stray.dll").write_bytes(b"oops")
        r2 = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(consumer2), "--tidy-log", str(tidy_log2), "--tidy-result", str(tidy_result2)],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r2.returncode, 0)
        self.assertIn("stray.dll", r2.stdout)

    def test_repair_tool_clauses_apply_only_to_repair_kind(self) -> None:
        repair_repo = self.tmp / "repair-tool"
        tidy_log, tidy_result = _make_consumer_fixture(repair_repo, tool_name="Fixer", kind="repair")
        r = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(repair_repo), "--tidy-log", str(tidy_log), "--tidy-result", str(tidy_result)],
            cwd=self.third_cwd,
        )
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        c25_row = next(ln for ln in r.stdout.splitlines() if ln.startswith("| C25 |"))
        self.assertIn("| NYE |", c25_row)

        univ_repo = self.tmp / "univ-tool"
        tidy_log2, tidy_result2 = _make_consumer_fixture(univ_repo, tool_name="Viewer", kind="universal")
        r2 = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(univ_repo), "--tidy-log", str(tidy_log2), "--tidy-result", str(tidy_result2)],
            cwd=self.third_cwd,
        )
        self.assertEqual(r2.returncode, 0, r2.stdout + r2.stderr)
        c25_row2 = next(ln for ln in r2.stdout.splitlines() if ln.startswith("| C25 |"))
        self.assertIn("| - |", c25_row2)

    def test_authoritative_owner_manifest_and_different_local_graph(self) -> None:
        # A consumer repo whose own todo/ graph is completely unrelated still
        # resolves profile owners deterministically from SDK's conformance-owners.json,
        # and refuses missing owners or spent exceptions when --todo-root is given.
        consumer = self.tmp / "unrelated-graph"
        tidy_log, tidy_result = _make_consumer_fixture(consumer)
        (consumer / "scripts").mkdir(exist_ok=True)
        (consumer / "scripts" / "todo-graph.py").write_text(
            "import sys\nsys.exit(1)\n", encoding="utf-8"
        )
        # Default (no --todo-root): ignores consumer's unrelated graph and succeeds.
        r_ok = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(consumer), "--tidy-log", str(tidy_log), "--tidy-result", str(tidy_result)],
            cwd=self.third_cwd,
        )
        self.assertEqual(r_ok.returncode, 0, r_ok.stdout + r_ok.stderr)

        # Explicit --todo-root pointing at a graph missing owners refuses by name.
        r_missing = _run_py(
            CONFORMANCE_SCRIPT,
            [
                "--root", str(consumer),
                "--todo-root", str(consumer),
                "--tidy-log", str(tidy_log),
                "--tidy-result", str(tidy_result),
            ],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_missing.returncode, 0)
        self.assertIn("does not resolve", r_missing.stdout + r_missing.stderr)

        # profile-check with --todo-root pointing at missing graph also refuses.
        r_prof = _run_py(PROFILE_SCRIPT, ["--todo-root", str(consumer)], cwd=self.third_cwd)
        self.assertNotEqual(r_prof.returncode, 0)
        self.assertIn("does not resolve", r_prof.stdout + r_prof.stderr)

        # --check-owners detects snapshot drift when a live owner changes status.
        drift_graph = self.tmp / "drift-graph"
        (drift_graph / "scripts").mkdir(parents=True)
        (drift_graph / "scripts" / "todo-graph.py").write_text(
            "import sys\n"
            "ref = sys.argv[-1]\n"
            "# Report D01 T01 s1 as shipped (exit 3) while snapshot says open\n"
            "if ref in ('D00 T01 \\u00a73', 'D07 T01 \\u00a71', 'D07 T01 \\u00a73', 'D01 T01 \\u00a71'):\n"
            "    sys.exit(3)\n"
            "sys.exit(0)\n",
            encoding="utf-8",
        )
        r_drift = _run_py(
            PROFILE_SCRIPT,
            ["--check-owners", "--todo-root", str(drift_graph)],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_drift.returncode, 0)
        self.assertIn("owner snapshot drift", r_drift.stdout + r_drift.stderr)

    def test_repro_check_passes_for_identical_and_refuses_mismatch(self) -> None:
        consumer_ok = self.tmp / "repro-ok"
        builder_ok = consumer_ok / "fake_build.py"
        _make_consumer_fixture(
            consumer_ok,
            build_command=[sys.executable, str(builder_ok)],
        )
        builder_ok.write_text(
            "from pathlib import Path\n"
            "p = Path('build/release/bin/WidgetTool.exe')\n"
            "p.parent.mkdir(parents=True, exist_ok=True)\n"
            "p.write_bytes(b'MZ-DETERMINISTIC-BYTES')\n",
            encoding="utf-8",
        )
        r_ok = _run_py(CONFORMANCE_SCRIPT, ["--root", str(consumer_ok), "--repro-check"], cwd=self.third_cwd)
        self.assertEqual(r_ok.returncode, 0, r_ok.stdout + r_ok.stderr)
        self.assertIn("repro identical across two clean builds", r_ok.stdout)

        consumer_bad = self.tmp / "repro-bad"
        builder_bad = consumer_bad / "fake_build.py"
        counter_file = self.tmp / "repro-counter.txt"
        _make_consumer_fixture(
            consumer_bad,
            build_command=[sys.executable, str(builder_bad)],
        )
        builder_bad.write_text(
            f"from pathlib import Path\n"
            f"c = Path({str(counter_file)!r})\n"
            f"n = int(c.read_text()) + 1 if c.exists() else 1\n"
            f"c.write_text(str(n))\n"
            f"p = Path('build/release/bin/WidgetTool.exe')\n"
            f"p.parent.mkdir(parents=True, exist_ok=True)\n"
            f"p.write_bytes(f'MZ-BUILD-{{n}}'.encode())\n",
            encoding="utf-8",
        )
        r_bad = _run_py(CONFORMANCE_SCRIPT, ["--root", str(consumer_bad), "--repro-check"], cwd=self.third_cwd)
        self.assertNotEqual(r_bad.returncode, 0)
        self.assertIn("not reproducible", r_bad.stdout + r_bad.stderr)

    def test_repro_check_cleans_custom_build_dirs_between_builds(self) -> None:
        consumer = self.tmp / "repro-custom-dir"
        builder = consumer / "custom_build.py"
        _make_consumer_fixture(
            consumer,
            build_command=[sys.executable, str(builder)],
        )
        cfg = json.loads((consumer / "conformance.json").read_text(encoding="utf-8"))
        cfg["build_dirs"] = ["custom_obj"]
        (consumer / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        # If custom_obj/cached.obj survives into build 2, the builder writes DIFFERENT bytes -> fails repro!
        builder.write_text(
            "from pathlib import Path\n"
            "obj = Path('custom_obj/cached.obj')\n"
            "reused = obj.exists()\n"
            "obj.parent.mkdir(parents=True, exist_ok=True)\n"
            "obj.write_bytes(b'obj')\n"
            "p = Path('build/release/bin/WidgetTool.exe')\n"
            "p.parent.mkdir(parents=True, exist_ok=True)\n"
            "p.write_bytes(b'REUSED' if reused else b'CLEAN-BUILD')\n",
            encoding="utf-8",
        )
        r = _run_py(CONFORMANCE_SCRIPT, ["--root", str(consumer), "--repro-check"], cwd=self.third_cwd)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("repro identical across two clean builds", r.stdout)

    def test_repro_check_missing_builder_preserves_existing_builds(self) -> None:
        consumer = self.tmp / "repro-no-builder"
        _make_consumer_fixture(consumer)
        rel_exe = consumer / "build" / "release" / "bin" / "WidgetTool.exe"
        dbg_exe = consumer / "build" / "debug" / "bin" / "WidgetTool.exe"
        self.assertTrue(rel_exe.is_file() and dbg_exe.is_file())
        r = _run_py(CONFORMANCE_SCRIPT, ["--root", str(consumer), "--repro-check"], cwd=self.third_cwd)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("existing builds left untouched", r.stdout + r.stderr)
        self.assertTrue(rel_exe.is_file(), "repro-check deleted Release exe before checking builder")
        self.assertTrue(dbg_exe.is_file(), "repro-check deleted Debug exe before checking builder")

    def test_standalone_src_shared_basename_fails_c23_and_null_tidy_target_refuses_cleanly(self) -> None:
        consumer = self.tmp / "src-shared-name"
        tidy_log, tidy_result = _make_consumer_fixture(consumer)
        (consumer / "src" / "settings.cpp").write_text("int s() { return 0; }\n", encoding="utf-8")
        # Refresh input hash in tidy_result so C24 passes and C23 is isolated.
        rec = json.loads(tidy_result.read_text(encoding="utf-8"))
        h = _CONF_MOD.load_ratchet(consumer).input_manifest(consumer)
        rec["inputs_sha256"] = h
        rec["build_inputs_sha256"] = h
        tidy_result.write_text(json.dumps(rec), encoding="utf-8")
        r = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(consumer), "--tidy-log", str(tidy_log), "--tidy-result", str(tidy_result)],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("carries a shared-layer name", r.stdout)

        consumer_null = self.tmp / "null-tidy-target"
        tidy_log_n, tidy_result_n = _make_consumer_fixture(consumer_null)
        cfg = json.loads((consumer_null / "conformance.json").read_text(encoding="utf-8"))
        cfg["tools"]["WidgetTool"]["tidy_target"] = None
        (consumer_null / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_null = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(consumer_null), "--tidy-log", str(tidy_log_n), "--tidy-result", str(tidy_result_n)],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_null.returncode, 0)
        self.assertIn("tidy_target: null", r_null.stdout + r_null.stderr)
        self.assertNotIn("TypeError", r_null.stdout + r_null.stderr)


class SmokeCliTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="resolute-smoke-cli-"))
        self.third_cwd = self.tmp / "third-cwd"
        self.third_cwd.mkdir()

    def tearDown(self) -> None:
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_list_tools_flavor_selection_and_unknown_tool_refusal(self) -> None:
        consumer = self.tmp / "standalone-app"
        _make_consumer_fixture(
            consumer,
            tool_name="SoloApp",
            exe_rel="build/release/bin/SoloApp.exe",
            debug_exe_rel="build/debug/bin/SoloApp.exe",
            dist_dir_rel="build/release/bin",
            about_present=True,
        )
        r_rel = _run_py(SMOKE_SCRIPT, ["--root", str(consumer), "--list-tools"], cwd=self.third_cwd)
        self.assertEqual(r_rel.returncode, 0, r_rel.stdout + r_rel.stderr)
        self.assertIn("SoloApp\t", r_rel.stdout)
        self.assertTrue(r_rel.stdout.strip().endswith(os.path.join("build", "release", "bin", "SoloApp.exe")))

        r_dbg = _run_py(
            SMOKE_SCRIPT,
            ["--root", str(consumer), "--flavor", "Debug", "--list-tools"],
            cwd=self.third_cwd,
        )
        self.assertEqual(r_dbg.returncode, 0, r_dbg.stdout + r_dbg.stderr)
        self.assertTrue(r_dbg.stdout.strip().endswith(os.path.join("build", "debug", "bin", "SoloApp.exe")))

        r_unk = _run_py(
            SMOKE_SCRIPT,
            ["--root", str(consumer), "--tools", "DoesNotExist", "--list-tools"],
            cwd=self.third_cwd,
        )
        self.assertEqual(r_unk.returncode, 2)
        self.assertIn("unknown tool selection", r_unk.stdout)

    def test_declared_about_surface_fails_when_ignored(self) -> None:
        smoke_mod = _load_module("sdk_smoke_run_for_surface_test", SMOKE_SCRIPT)
        consumer = self.tmp / "about-deaf"
        _make_consumer_fixture(consumer, tool_name="DeafApp", about_present=True)
        fixture_script = SDK_ROOT / "scripts" / "smoke_fixture.py"
        saved_root, saved_smoke, saved_prev = smoke_mod.ROOT, smoke_mod.SMOKE_DIR, smoke_mod.PREV_DIR
        saved_timeouts = dict(smoke_mod.TIMEOUTS)
        try:
            smoke_mod._set_root(consumer)
            smoke_mod.TIMEOUTS["dialog"] = 1.5
            run_obj = smoke_mod.ToolRun(
                "DeafApp",
                Path(sys.executable),
                [str(fixture_script), "deaf"],
                start_timeout=30.0,
            )
            smoke_mod.drive_tool(
                run_obj,
                consumer / "build" / "smoke",
                consumer / "build" / "smoke" / "prev",
                False,
                0.0,
            )
            about_rows = [r for r in run_obj.rows if r[1] == "about"]
            self.assertEqual(len(about_rows), 1, run_obj.rows)
            self.assertEqual(about_rows[0][2], "fail", about_rows)
            self.assertIn("did not appear", about_rows[0][3])
        finally:
            smoke_mod.TIMEOUTS.update(saved_timeouts)
            smoke_mod._set_root(saved_root)
            smoke_mod.SMOKE_DIR = saved_smoke
            smoke_mod.PREV_DIR = saved_prev

    def test_smoke_output_junction_refused_and_sentinel_survives(self) -> None:
        outside = self.tmp / "outside-smoke"
        outside.mkdir()
        sentinel = outside / "smoke-report.md"
        sentinel.write_text("KEEP-ME", encoding="utf-8")

        consumer = self.tmp / "smoke-junction"
        _make_consumer_fixture(consumer)
        (consumer / "build").mkdir(exist_ok=True)
        link = consumer / "build" / "smoke"
        mk = subprocess.run(
            ["cmd", "/c", "mklink", "/J", str(link), str(outside)],
            capture_output=True,
            text=True,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        self.assertEqual(mk.returncode, 0, mk.stdout + mk.stderr)
        try:
            r = _run_py(SMOKE_SCRIPT, ["--root", str(consumer)], cwd=self.third_cwd)
            self.assertEqual(r.returncode, 2)
            self.assertIn("escapes consumer root", r.stdout + r.stderr)
            self.assertEqual(sentinel.read_text(encoding="utf-8"), "KEEP-ME")
        finally:
            if link.exists():
                os.rmdir(link)

    def test_debug_vs_release_flavor_launches_matching_binary_and_elevated_root_is_absolute(self) -> None:
        smoke_mod = _load_module("sdk_smoke_run_for_flavor_test", SMOKE_SCRIPT)
        consumer = self.tmp / "flavor-app"
        _make_consumer_fixture(
            consumer,
            tool_name="FlavorApp",
            exe_rel="build/release/bin/FlavorApp.exe",
            debug_exe_rel="build/debug/bin/FlavorApp.exe",
        )
        launched: list[Path] = []

        def fake_drive(run_obj, *args, **kwargs):
            launched.append(run_obj.exe)
            for step, _exp in smoke_mod.step_table(run_obj.name):
                run_obj.record(step, "pass", "stub")
            return False

        saved = {k: getattr(smoke_mod, k) for k in ("ROOT", "SMOKE_DIR", "PREV_DIR", "drive_tool", "admission", "last_input_tick")}
        try:
            smoke_mod.drive_tool = fake_drive
            smoke_mod.admission = lambda v, n, e: (True, "visible (test)", False)
            smoke_mod.last_input_tick = lambda: 100
            rc_dbg = smoke_mod.main(["--root", str(consumer), "--flavor", "Debug", "--visible"])
            rc_rel = smoke_mod.main(["--root", str(consumer), "--flavor", "Release", "--visible"])
            self.assertEqual(rc_dbg, 0)
            self.assertEqual(rc_rel, 0)
            self.assertEqual(len(launched), 2)
            self.assertTrue(str(launched[0]).endswith(os.path.join("build", "debug", "bin", "FlavorApp.exe")), launched)
            self.assertTrue(str(launched[1]).endswith(os.path.join("build", "release", "bin", "FlavorApp.exe")), launched)

            # Relative --root is normalized to an absolute path for UAC relaunch.
            child_argv = smoke_mod.elevated_child_args(
                ["--elevate", "--root", "FlavorApp", "--visible"],
                resolved_root=consumer.resolve(),
            )
            self.assertIn(str(consumer.resolve()), child_argv)
            self.assertNotIn("FlavorApp", child_argv)
            self.assertIn("--elevated-child", child_argv)
        finally:
            smoke_mod._set_root(saved["ROOT"])
            smoke_mod.SMOKE_DIR = saved["SMOKE_DIR"]
            smoke_mod.PREV_DIR = saved["PREV_DIR"]
            smoke_mod.drive_tool = saved["drive_tool"]
            smoke_mod.admission = saved["admission"]
            smoke_mod.last_input_tick = saved["last_input_tick"]

    def test_about_title_contains_rejects_wrong_dialog_and_accepts_matching_dialog(self) -> None:
        smoke_mod = _load_module("sdk_smoke_run_for_title_test", SMOKE_SCRIPT)
        dialog_fixture = self.tmp / "dialog_fixture.py"
        dialog_fixture.write_text(
            "import ctypes, sys\n"
            "from ctypes import wintypes\n"
            "user32 = ctypes.WinDLL('user32', use_last_error=True)\n"
            "gdi32 = ctypes.WinDLL('gdi32', use_last_error=True)\n"
            "kernel32 = ctypes.WinDLL('kernel32', use_last_error=True)\n"
            "WM_COMMAND, WM_CLOSE, WM_DESTROY, WM_PAINT = 0x0111, 0x0010, 0x0002, 0x000F\n"
            "DIALOG_TITLE = sys.argv[1]\n"
            "WNDPROC = ctypes.WINFUNCTYPE(ctypes.c_ssize_t, wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)\n"
            "class WNDCLASSW(ctypes.Structure):\n"
            "    _fields_ = [('style', wintypes.UINT), ('lpfnWndProc', WNDPROC), ('cbClsExtra', ctypes.c_int),\n"
            "                ('cbWndExtra', ctypes.c_int), ('hInstance', wintypes.HINSTANCE), ('hIcon', wintypes.HANDLE),\n"
            "                ('hCursor', wintypes.HANDLE), ('hbrBackground', wintypes.HANDLE),\n"
            "                ('lpszMenuName', wintypes.LPCWSTR), ('lpszClassName', wintypes.LPCWSTR)]\n"
            "class PAINTSTRUCT(ctypes.Structure):\n"
            "    _fields_ = [('hdc', wintypes.HDC), ('fErase', wintypes.BOOL), ('rcPaint', wintypes.RECT),\n"
            "                ('fRestore', wintypes.BOOL), ('fIncUpdate', wintypes.BOOL), ('rgbReserved', ctypes.c_byte * 32)]\n"
            "user32.DefWindowProcW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]\n"
            "user32.DefWindowProcW.restype = ctypes.c_ssize_t\n"
            "def wndproc(hwnd, msg, wp, lp):\n"
            "    if msg == WM_PAINT:\n"
            "        ps = PAINTSTRUCT()\n"
            "        hdc = user32.BeginPaint(hwnd, ctypes.byref(ps))\n"
            "        for i in range(4):\n"
            "            br = gdi32.CreateSolidBrush(0x00102030 * (i + 1))\n"
            "            rc = wintypes.RECT(i * 40, 0, (i + 1) * 40, 120)\n"
            "            user32.FillRect(hdc, ctypes.byref(rc), br)\n"
            "            gdi32.DeleteObject(br)\n"
            "        user32.EndPaint(hwnd, ctypes.byref(ps))\n"
            "        return 0\n"
            "    if msg == WM_COMMAND and (wp & 0xFFFF) == 4001:\n"
            "        user32.MessageBoxW(hwnd, 'body', DIALOG_TITLE, 0)\n"
            "        return 0\n"
            "    if msg == WM_CLOSE:\n"
            "        user32.DestroyWindow(hwnd); return 0\n"
            "    if msg == WM_DESTROY:\n"
            "        user32.PostQuitMessage(0); return 0\n"
            "    return user32.DefWindowProcW(hwnd, msg, wp, lp)\n"
            "proc_cb = WNDPROC(wndproc)\n"
            "hinst = kernel32.GetModuleHandleW(None)\n"
            "wc = WNDCLASSW(lpfnWndProc=proc_cb, hInstance=hinst, lpszClassName='ResoluteTitleTest')\n"
            "user32.RegisterClassW(ctypes.byref(wc))\n"
            "hwnd = user32.CreateWindowExW(0, 'ResoluteTitleTest', 'Main', 0x10CF0000, 100, 100, 240, 160, 0, 0, hinst, 0)\n"
            "user32.ShowWindow(hwnd, 4)\n"
            "msg = wintypes.MSG()\n"
            "while user32.GetMessageW(ctypes.byref(msg), 0, 0, 0) > 0:\n"
            "    user32.TranslateMessage(ctypes.byref(msg))\n"
            "    user32.DispatchMessageW(ctypes.byref(msg))\n",
            encoding="utf-8",
        )
        consumer = self.tmp / "about-title-check"
        _make_consumer_fixture(consumer, tool_name="TitleApp", about_present=True)
        cfg = json.loads((consumer / "conformance.json").read_text(encoding="utf-8"))
        cfg["tools"]["TitleApp"]["surfaces"]["about"]["title_contains"] = "About TitleApp"
        (consumer / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")

        saved_root, saved_smoke, saved_prev = smoke_mod.ROOT, smoke_mod.SMOKE_DIR, smoke_mod.PREV_DIR
        saved_real_tools = smoke_mod.real_tools
        saved_timeouts = dict(smoke_mod.TIMEOUTS)
        try:
            smoke_mod.TIMEOUTS["dialog"] = 4.0
            # Wrong dialog title ("Error") must FAIL the about row AND exit nonzero (1) through main().
            smoke_mod.real_tools = lambda only=None, flavor="Release": [
                smoke_mod.ToolRun("TitleApp", Path(sys.executable), [str(dialog_fixture), "Error"], start_timeout=10.0)
            ]
            rc_bad = smoke_mod.main(["--root", str(consumer), "--visible"])
            bad_report = (consumer / "build" / "smoke" / "smoke-report.md").read_text(encoding="utf-8")
            self.assertEqual(rc_bad, 1, bad_report)
            self.assertIn("| TitleApp | about | fail |", bad_report)
            self.assertIn("did not contain", bad_report)
            self.assertIn("Suite verdict: **fail**", bad_report)

            # Matching dialog title ("About TitleApp") must PASS the about row AND exit 0 through main().
            smoke_mod.real_tools = lambda only=None, flavor="Release": [
                smoke_mod.ToolRun(
                    "TitleApp", Path(sys.executable), [str(dialog_fixture), "About TitleApp"], start_timeout=10.0
                )
            ]
            rc_good = smoke_mod.main(["--root", str(consumer), "--visible"])
            good_report = (consumer / "build" / "smoke" / "smoke-report.md").read_text(encoding="utf-8")
            self.assertEqual(rc_good, 0, good_report)
            self.assertIn("| TitleApp | about | pass |", good_report)
            self.assertIn("Suite verdict: **pass**", good_report)
        finally:
            smoke_mod.real_tools = saved_real_tools
            smoke_mod.TIMEOUTS.update(saved_timeouts)
            smoke_mod._set_root(saved_root)
            smoke_mod.SMOKE_DIR = saved_smoke
            smoke_mod.PREV_DIR = saved_prev

    def test_menu_binding_and_preferences_surface_enforced_through_main(self) -> None:
        smoke_mod = _load_module("sdk_smoke_run_for_menu_pref_test", SMOKE_SCRIPT)
        menu_fixture = self.tmp / "menu_pref_fixture.py"
        menu_fixture.write_text(
            "import ctypes, sys\n"
            "from ctypes import wintypes\n"
            "user32 = ctypes.WinDLL('user32', use_last_error=True)\n"
            "gdi32 = ctypes.WinDLL('gdi32', use_last_error=True)\n"
            "kernel32 = ctypes.WinDLL('kernel32', use_last_error=True)\n"
            "WM_COMMAND, WM_CLOSE, WM_DESTROY, WM_PAINT = 0x0111, 0x0010, 0x0002, 0x000F\n"
            "MF_STRING, MF_POPUP, MF_GRAYED = 0x0000, 0x0010, 0x0001\n"
            "MODE = sys.argv[1]\n"
            "WNDPROC = ctypes.WINFUNCTYPE(ctypes.c_ssize_t, wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)\n"
            "class WNDCLASSW(ctypes.Structure):\n"
            "    _fields_ = [('style', wintypes.UINT), ('lpfnWndProc', WNDPROC), ('cbClsExtra', ctypes.c_int),\n"
            "                ('cbWndExtra', ctypes.c_int), ('hInstance', wintypes.HINSTANCE), ('hIcon', wintypes.HANDLE),\n"
            "                ('hCursor', wintypes.HANDLE), ('hbrBackground', wintypes.HANDLE),\n"
            "                ('lpszMenuName', wintypes.LPCWSTR), ('lpszClassName', wintypes.LPCWSTR)]\n"
            "class PAINTSTRUCT(ctypes.Structure):\n"
            "    _fields_ = [('hdc', wintypes.HDC), ('fErase', wintypes.BOOL), ('rcPaint', wintypes.RECT),\n"
            "                ('fRestore', wintypes.BOOL), ('fIncUpdate', wintypes.BOOL), ('rgbReserved', ctypes.c_byte * 32)]\n"
            "user32.DefWindowProcW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]\n"
            "user32.DefWindowProcW.restype = ctypes.c_ssize_t\n"
            "def wndproc(hwnd, msg, wp, lp):\n"
            "    if msg == WM_PAINT:\n"
            "        ps = PAINTSTRUCT()\n"
            "        hdc = user32.BeginPaint(hwnd, ctypes.byref(ps))\n"
            "        for i in range(4):\n"
            "            br = gdi32.CreateSolidBrush(0x00152535 * (i + 1))\n"
            "            rc = wintypes.RECT(i * 40, 0, (i + 1) * 40, 120)\n"
            "            user32.FillRect(hdc, ctypes.byref(rc), br)\n"
            "            gdi32.DeleteObject(br)\n"
            "        user32.EndPaint(hwnd, ctypes.byref(ps))\n"
            "        return 0\n"
            "    if msg == WM_COMMAND:\n"
            "        cid = wp & 0xFFFF\n"
            "        if cid == 4001:\n"
            "            user32.MessageBoxW(hwnd, 'about', 'About MenuApp', 0); return 0\n"
            "        if cid == 4002:\n"
            "            if MODE == 'pref-ignore':\n"
            "                return 0\n"
            "            if MODE == 'pref-undismissable':\n"
            "                user32.MessageBoxW(hwnd, 'prefs', 'Preferences', 4); return 0\n"
            "            title = 'WrongPrefTitle' if MODE == 'pref-wrong-title' else 'Preferences'\n"
            "            user32.MessageBoxW(hwnd, 'prefs', title, 0); return 0\n"
            "    if msg == WM_CLOSE:\n"
            "        user32.DestroyWindow(hwnd); return 0\n"
            "    if msg == WM_DESTROY:\n"
            "        user32.PostQuitMessage(0); return 0\n"
            "    return user32.DefWindowProcW(hwnd, msg, wp, lp)\n"
            "proc_cb = WNDPROC(wndproc)\n"
            "hinst = kernel32.GetModuleHandleW(None)\n"
            "wc = WNDCLASSW(lpfnWndProc=proc_cb, hInstance=hinst, lpszClassName='ResoluteMenuPrefTest')\n"
            "user32.RegisterClassW(ctypes.byref(wc))\n"
            "hmenu = user32.CreateMenu()\n"
            "hhelp = user32.CreatePopupMenu()\n"
            "if MODE == 'menu-disabled':\n"
            "    user32.AppendMenuW(hhelp, MF_STRING | MF_GRAYED, 4001, '&About MenuApp')\n"
            "elif MODE == 'menu-misbound':\n"
            "    user32.AppendMenuW(hhelp, MF_STRING, 4999, '&About MenuApp')\n"
            "elif MODE != 'menu-missing':\n"
            "    user32.AppendMenuW(hhelp, MF_STRING, 4001, '&About MenuApp')\n"
            "user32.AppendMenuW(hmenu, MF_POPUP, hhelp, '&Help')\n"
            "hfile = user32.CreatePopupMenu()\n"
            "user32.AppendMenuW(hfile, MF_STRING, 4002, '&Preferences')\n"
            "user32.AppendMenuW(hmenu, MF_POPUP, hfile, '&File')\n"
            "hwnd = user32.CreateWindowExW(0, 'ResoluteMenuPrefTest', 'Main', 0x10CF0000, 100, 100, 240, 160, 0, hmenu, hinst, 0)\n"
            "user32.ShowWindow(hwnd, 4)\n"
            "msg = wintypes.MSG()\n"
            "while user32.GetMessageW(ctypes.byref(msg), 0, 0, 0) > 0:\n"
            "    user32.TranslateMessage(ctypes.byref(msg))\n"
            "    user32.DispatchMessageW(ctypes.byref(msg))\n",
            encoding="utf-8",
        )
        consumer = self.tmp / "menu-pref-app"
        _make_consumer_fixture(consumer, tool_name="MenuApp", about_present=True)
        cfg = json.loads((consumer / "conformance.json").read_text(encoding="utf-8"))
        cfg["tools"]["MenuApp"]["surfaces"]["about"] = {
            "present": True, "command_id": 4001, "menu": ["Help", "About MenuApp"], "title_contains": "About MenuApp"
        }
        cfg["tools"]["MenuApp"]["surfaces"]["preferences"] = {
            "present": True, "command_id": 4002, "menu": ["File", "Preferences"], "title_contains": "Preferences"
        }
        (consumer / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")

        saved_root, saved_smoke, saved_prev = smoke_mod.ROOT, smoke_mod.SMOKE_DIR, smoke_mod.PREV_DIR
        saved_real_tools = smoke_mod.real_tools
        saved_timeouts = dict(smoke_mod.TIMEOUTS)
        try:
            smoke_mod.TIMEOUTS["dialog"] = 2.0
            smoke_mod.TIMEOUTS["message"] = 1.5

            def run_mode(mode: str) -> tuple[int, str]:
                smoke_mod.real_tools = lambda only=None, flavor="Release": [
                    smoke_mod.ToolRun("MenuApp", Path(sys.executable), [str(menu_fixture), mode], start_timeout=10.0)
                ]
                rc = smoke_mod.main(["--root", str(consumer), "--visible"])
                rep = (consumer / "build" / "smoke" / "smoke-report.md").read_text(encoding="utf-8")
                return rc, rep

            rc_ok, rep_ok = run_mode("ok")
            self.assertEqual(rc_ok, 0, rep_ok)
            self.assertIn("| MenuApp | about | pass |", rep_ok)
            self.assertIn("| MenuApp | preferences | pass |", rep_ok)

            self.assertEqual(smoke_mod._norm_menu_label("R&&D\tCtrl+R"), "r&d")
            self.assertEqual(smoke_mod._norm_menu_label("&File\tAlt+F"), "file")

            for bad_mode, step, needle in (
                ("menu-missing", "about", "missing"),
                ("menu-disabled", "about", "is disabled"),
                ("menu-misbound", "about", "binds to command 4999"),
                ("pref-ignore", "preferences", "did not appear"),
                ("pref-wrong-title", "preferences", "did not contain"),
                ("pref-undismissable", "preferences", "did not dismiss"),
            ):
                rc_b, rep_b = run_mode(bad_mode)
                self.assertEqual(rc_b, 1, f"{bad_mode}: {rep_b}")
                self.assertIn(f"| MenuApp | {step} | fail |", rep_b)
                self.assertIn(needle, rep_b)
        finally:
            smoke_mod.real_tools = saved_real_tools
            smoke_mod.TIMEOUTS.update(saved_timeouts)
            smoke_mod._set_root(saved_root)
            smoke_mod.SMOKE_DIR = saved_smoke
            smoke_mod.PREV_DIR = saved_prev

    def test_round1_config_and_owners_hardening(self) -> None:
        # #1: build_dirs overlapping source_dirs is refused.
        c_overlap = self.tmp / "overlap-build-dirs"
        _make_consumer_fixture(c_overlap)
        cfg = json.loads((c_overlap / "conformance.json").read_text(encoding="utf-8"))
        cfg["build_dirs"] = ["src"]
        (c_overlap / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        with self.assertRaises(cc.ConfigError) as ctx:
            cc.load_conformance_config(c_overlap)
        self.assertIn("protected path", str(ctx.exception))

        # #4: case-insensitive dist_dir coverage on Windows.
        c_case = self.tmp / "case-dist-dir"
        _make_consumer_fixture(c_case, dist_dir_rel="BUILD/RELEASE/BIN")
        loaded = cc.load_conformance_config(c_case)
        self.assertEqual(loaded["tools"]["WidgetTool"]["dist_dir"], "BUILD/RELEASE/BIN")

        # #5: preferences.present=true with command_id=null is refused.
        c_pref_null = self.tmp / "pref-null-cid"
        _make_consumer_fixture(c_pref_null)
        cfg_p = json.loads((c_pref_null / "conformance.json").read_text(encoding="utf-8"))
        cfg_p["tools"]["WidgetTool"]["surfaces"]["preferences"] = {"present": True, "command_id": None}
        (c_pref_null / "conformance.json").write_text(json.dumps(cfg_p), encoding="utf-8")
        with self.assertRaises(cc.ConfigError) as ctx_p:
            cc.load_conformance_config(c_pref_null)
        self.assertIn("command_id", str(ctx_p.exception))

        # #3: --check-owners refuses a snapshot missing a profile clause owner.
        prof_mod = _load_module("sdk_profile_check_owners_test", PROFILE_SCRIPT)
        snap = json.loads((SDK_ROOT / "docs" / "conformance-owners.json").read_text(encoding="utf-8"))
        first_owner = next(iter(snap["owners"]))
        del snap["owners"][first_owner]
        bad_snap = self.tmp / "missing-owner.json"
        bad_snap.write_text(json.dumps(snap), encoding="utf-8")
        mismatches = prof_mod.check_owners_freshness(
            SDK_ROOT,
            live_resolve=lambda ref: snap["owners"].get(ref, "open"),
            owners_path=bad_snap,
        )
        self.assertTrue(
            any("missing from" in m and first_owner in m for m in mismatches),
            f"expected missing-owner mismatch for {first_owner}, got {mismatches}",
        )

    def test_repro_check_refuses_tracked_resource_and_asset_dirs_without_touching_exe(self) -> None:
        creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
        for bad_dir, tracked_file in (("resources", "resources/app.rc"), ("assets", "assets/logo.ico")):
            consumer = self.tmp / f"repro-tracked-{bad_dir}"
            builder = consumer / "noop_build.py"
            _make_consumer_fixture(consumer, build_command=[sys.executable, str(builder)])
            builder.write_text("raise SystemExit(0)\n", encoding="utf-8")
            asset = consumer / Path(*tracked_file.split("/"))
            asset.parent.mkdir(parents=True, exist_ok=True)
            asset.write_text("KEEP-ASSET\n", encoding="utf-8")
            exe = consumer / "build" / "release" / "bin" / "WidgetTool.exe"
            exe.write_bytes(b"KEEP-EXISTING-EXE")
            for cmd in (
                ["git", "init"],
                ["git", "config", "user.email", "test@example.com"],
                ["git", "config", "user.name", "Test"],
                ["git", "add", tracked_file],
            ):
                gp = subprocess.run(cmd, cwd=consumer, capture_output=True, text=True, creationflags=creationflags)
                self.assertEqual(gp.returncode, 0, gp.stdout + gp.stderr)
            cfg = json.loads((consumer / "conformance.json").read_text(encoding="utf-8"))
            cfg["build_dirs"] = [bad_dir]
            (consumer / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
            r = _run_py(CONFORMANCE_SCRIPT, ["--root", str(consumer), "--repro-check"], cwd=self.third_cwd)
            self.assertNotEqual(r.returncode, 0, f"{bad_dir} unexpectedly accepted: {r.stdout + r.stderr}")
            self.assertTrue(asset.is_file(), f"tracked asset {tracked_file} was deleted!")
            self.assertEqual(asset.read_text(encoding="utf-8"), "KEEP-ASSET\n")
            self.assertTrue(exe.is_file(), f"existing exe was deleted on {bad_dir} refusal!")
            self.assertEqual(exe.read_bytes(), b"KEEP-EXISTING-EXE")

    def test_in_checkout_junction_build_dir_uppercase_dist_and_source_commit_provenance(self) -> None:
        creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
        # #8: uppercase dist_dir passes shipped_set_problems on Windows.
        c_case = self.tmp / "shipped-case-dist"
        _make_consumer_fixture(c_case, dist_dir_rel="BUILD/RELEASE/BIN")
        loaded = cc.load_conformance_config(c_case)
        self.assertEqual(_CONF_MOD.shipped_set_problems(c_case, loaded["tools"]), [])

        # Duplicate shipped paths (including case-only duplicates on Windows) are refused.
        cfg_dup = json.loads((c_case / "conformance.json").read_text(encoding="utf-8"))
        cfg_dup["tools"]["WidgetTool"]["shipped"].append("BUILD/RELEASE/BIN/WidgetTool.exe")
        (c_case / "conformance.json").write_text(json.dumps(cfg_dup), encoding="utf-8")
        with self.assertRaises(cc.ConfigError) as ctx_dup:
            cc.load_conformance_config(c_case)
        self.assertIn("duplicate shipped path", str(ctx_dup.exception))

        # Missing declared source_dir fails C23 instead of passing silently.
        c_nosrc = self.tmp / "missing-src-dir"
        _make_consumer_fixture(c_nosrc)
        shutil.rmtree(c_nosrc / "src")
        spec_nosrc = cc.load_conformance_config(c_nosrc)["tools"]["WidgetTool"]
        verdict_nosrc, detail_nosrc = _CONF_MOD.eval_layout(c_nosrc, "WidgetTool", spec_nosrc, {})
        self.assertEqual(verdict_nosrc, "FAIL")
        self.assertIn("is missing", detail_nosrc)

        # #9 / #8 (round 2): authentic source_commit passes in a real git fixture; invalid SHA fails.
        prof_mod = _load_module("sdk_profile_check_prov_test", PROFILE_SCRIPT)
        snap = json.loads((SDK_ROOT / "docs" / "conformance-owners.json").read_text(encoding="utf-8"))
        git_todo = self.tmp / "todo-prov-repo"
        (git_todo / "todo").mkdir(parents=True)
        (git_todo / "todo" / "index.md").write_text("# todo\n", encoding="utf-8")
        for cmd in (
            ["git", "init"],
            ["git", "config", "user.email", "test@example.com"],
            ["git", "config", "user.name", "Test"],
            ["git", "add", "todo/index.md"],
            ["git", "commit", "-m", "init"],
        ):
            gp = subprocess.run(cmd, cwd=git_todo, capture_output=True, text=True, creationflags=creationflags)
            self.assertEqual(gp.returncode, 0, gp.stdout + gp.stderr)
        real_head = subprocess.run(
            ["git", "rev-parse", "HEAD"], cwd=git_todo, capture_output=True, text=True, creationflags=creationflags
        ).stdout.strip()
        good_prov = self.tmp / "good-prov-owners.json"
        snap["source_commit"] = real_head
        good_prov.write_text(json.dumps(snap), encoding="utf-8")
        self.assertEqual(
            prof_mod.check_owners_freshness(
                git_todo, live_resolve=lambda ref: snap["owners"].get(ref, "open"), owners_path=good_prov
            ),
            [],
        )
        snap["source_commit"] = "0000000000000000000000000000000000000000"
        bad_prov = self.tmp / "bad-prov-owners.json"
        bad_prov.write_text(json.dumps(snap), encoding="utf-8")
        mismatches = prof_mod.check_owners_freshness(
            git_todo,
            live_resolve=lambda ref: snap["owners"].get(ref, "open"),
            owners_path=bad_prov,
        )
        self.assertTrue(any("source_commit" in m for m in mismatches), f"expected provenance mismatch, got {mismatches}")

        # #3 (round 2): moved owner is rejected by profile-check main().
        saved_make = prof_mod._cc.make_owner_resolver
        try:
            prof_mod._cc.make_owner_resolver = lambda *_a, **_kw: (lambda _ref: "moved")
            self.assertEqual(prof_mod.main([]), 1)
        finally:
            prof_mod._cc.make_owner_resolver = saved_make

        # #4 (round 2): consumer checkout inside a parent directory named 'build' still enforces C23.
        c_under_build = self.tmp / "build" / "WidgetInBuild"
        _make_consumer_fixture(c_under_build)
        (c_under_build / "src" / "settings.cpp").write_text("int bad() { return 1; }\n", encoding="utf-8")
        spec_ub = cc.load_conformance_config(c_under_build)["tools"]["WidgetTool"]
        verdict_ub, detail_ub = _CONF_MOD.eval_layout(c_under_build, "WidgetTool", spec_ub, {})
        self.assertEqual(verdict_ub, "FAIL", detail_ub)
        self.assertIn("shared-layer name", detail_ub)

        # #6 (round 2): case-only exe vs shipped difference accepted on Windows.
        c_execase = self.tmp / "exe-shipped-case"
        _make_consumer_fixture(c_execase)
        cfg_ec = json.loads((c_execase / "conformance.json").read_text(encoding="utf-8"))
        cfg_ec["tools"]["WidgetTool"]["shipped"] = ["BUILD/RELEASE/BIN/WIDGETTOOL.EXE"]
        (c_execase / "conformance.json").write_text(json.dumps(cfg_ec), encoding="utf-8")
        self.assertIn("WidgetTool", cc.load_conformance_config(c_execase)["tools"])

        # #2 (round 2): nested consumer inside a parent git repo refuses tracked build_dir without deleting it.
        parent_git = self.tmp / "parent-git-repo"
        nested = parent_git / "tools" / "NestedApp"
        nested_builder = nested / "noop_build.py"
        _make_consumer_fixture(nested, build_command=[sys.executable, str(nested_builder)])
        nested_builder.write_text("raise SystemExit(0)\n", encoding="utf-8")
        nested_asset = nested / "assets" / "logo.ico"
        nested_asset.parent.mkdir(parents=True, exist_ok=True)
        nested_asset.write_text("KEEP-NESTED\n", encoding="utf-8")
        nested_exe = nested / "build" / "release" / "bin" / "WidgetTool.exe"
        nested_exe.write_bytes(b"KEEP-NESTED-EXE")
        for cmd in (
            ["git", "init"],
            ["git", "config", "user.email", "test@example.com"],
            ["git", "config", "user.name", "Test"],
            ["git", "add", "tools/NestedApp/assets/logo.ico"],
        ):
            gp = subprocess.run(cmd, cwd=parent_git, capture_output=True, text=True, creationflags=creationflags)
            self.assertEqual(gp.returncode, 0, gp.stdout + gp.stderr)
        cfg_n = json.loads((nested / "conformance.json").read_text(encoding="utf-8"))
        cfg_n["build_dirs"] = ["assets"]
        (nested / "conformance.json").write_text(json.dumps(cfg_n), encoding="utf-8")
        r_nested = _run_py(CONFORMANCE_SCRIPT, ["--root", str(nested), "--repro-check"], cwd=self.third_cwd)
        self.assertNotEqual(r_nested.returncode, 0, r_nested.stdout + r_nested.stderr)
        self.assertEqual(nested_asset.read_text(encoding="utf-8"), "KEEP-NESTED\n")
        self.assertEqual(nested_exe.read_bytes(), b"KEEP-NESTED-EXE")

        # Gap 1 (completion): git-tracked executable is refused before unlinking, preserving local edits.
        c_trk_exe = self.tmp / "repro-tracked-exe"
        b_trk = c_trk_exe / "noop_build.py"
        _make_consumer_fixture(c_trk_exe, build_command=[sys.executable, str(b_trk)])
        b_trk.write_text("raise SystemExit(0)\n", encoding="utf-8")
        trk_exe = c_trk_exe / "build" / "release" / "bin" / "WidgetTool.exe"
        trk_exe.write_bytes(b"TRACKED-EXE-V1")
        for cmd in (
            ["git", "init"],
            ["git", "config", "user.email", "test@example.com"],
            ["git", "config", "user.name", "Test"],
            ["git", "add", "build/release/bin/WidgetTool.exe"],
        ):
            gp = subprocess.run(cmd, cwd=c_trk_exe, capture_output=True, text=True, creationflags=creationflags)
            self.assertEqual(gp.returncode, 0, gp.stdout + gp.stderr)
        trk_exe.write_bytes(b"TRACKED-EXE-LOCAL-EDIT")
        cfg_te = json.loads((c_trk_exe / "conformance.json").read_text(encoding="utf-8"))
        cfg_te["build_dirs"] = ["scratch_obj"]
        (c_trk_exe / "conformance.json").write_text(json.dumps(cfg_te), encoding="utf-8")
        r_te = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c_trk_exe), "--repro-check"], cwd=self.third_cwd)
        self.assertNotEqual(r_te.returncode, 0, r_te.stdout + r_te.stderr)
        self.assertIn("git-tracked", r_te.stdout + r_te.stderr)
        self.assertEqual(trk_exe.read_bytes(), b"TRACKED-EXE-LOCAL-EDIT")

        # Gap 2 (completion): consumer-relative build_command[0] works from a third working directory via --root.
        c_rel_cmd = self.tmp / "repro-rel-builder"
        rel_builder = c_rel_cmd / "tools" / "build_it.cmd"
        _make_consumer_fixture(c_rel_cmd, build_command=["tools/build_it.cmd"])
        rel_builder.parent.mkdir(parents=True, exist_ok=True)
        rel_builder.write_text(
            f'@echo off\r\n"{sys.executable}" -c "from pathlib import Path; '
            "p = Path('build/release/bin/WidgetTool.exe'); p.parent.mkdir(parents=True, exist_ok=True); "
            "p.write_bytes(b'REL-BUILDER-OK')\"\r\n",
            encoding="utf-8",
        )
        r_rel = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c_rel_cmd), "--repro-check"], cwd=self.third_cwd)
        self.assertEqual(r_rel.returncode, 0, r_rel.stdout + r_rel.stderr)
        self.assertIn("repro identical across two clean builds", r_rel.stdout)

        # Explicit relative and explicit absolute Windows builder paths without PATHEXT extension still resolve .cmd/.exe.
        cfg_rel_noext = json.loads((c_rel_cmd / "conformance.json").read_text(encoding="utf-8"))
        cfg_rel_noext["build_command"] = ["tools/build_it"]
        (c_rel_cmd / "conformance.json").write_text(json.dumps(cfg_rel_noext), encoding="utf-8")
        r_rel_noext = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c_rel_cmd), "--repro-check"], cwd=self.third_cwd)
        self.assertEqual(r_rel_noext.returncode, 0, r_rel_noext.stdout + r_rel_noext.stderr)
        self.assertIn("repro identical across two clean builds", r_rel_noext.stdout)

        cfg_rel_noext["build_command"] = [str(rel_builder.with_suffix("").resolve())]
        (c_rel_cmd / "conformance.json").write_text(json.dumps(cfg_rel_noext), encoding="utf-8")
        r_abs_noext = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c_rel_cmd), "--repro-check"], cwd=self.third_cwd)
        self.assertEqual(r_abs_noext.returncode, 0, r_abs_noext.stdout + r_abs_noext.stderr)
        self.assertIn("repro identical across two clean builds", r_abs_noext.stdout)

        # Bare command name without PATHEXT (including dotted version names like tool.1.2) prefers
        # runnable PATHEXT (.cmd) over extensionless shell scripts and ignores checkout decoys.
        c_shadow = self.tmp / "repro-bare-no-shadow"
        path_bin = self.tmp / "fake-path-bin"
        path_bin.mkdir()
        _make_consumer_fixture(c_shadow, build_command=["resolute_builder.1.2"])
        # Decoy in consumer root would fail with exit 99 if executed.
        (c_shadow / "resolute_builder.1.2.cmd").write_text("@echo off\r\nexit /b 99\r\n", encoding="utf-8")
        # Extensionless shell script beside .cmd on PATH must be skipped in favor of .cmd on Windows.
        (path_bin / "resolute_builder.1.2").write_text("#!/bin/sh\nexit 88\n", encoding="utf-8")
        # Real builder on PATH produces deterministic exe.
        (path_bin / "resolute_builder.1.2.cmd").write_text(
            f'@echo off\r\n"{sys.executable}" -c "from pathlib import Path; '
            "p = Path('build/release/bin/WidgetTool.exe'); p.parent.mkdir(parents=True, exist_ok=True); "
            "p.write_bytes(b'PATH-BUILDER-OK')\"\r\n",
            encoding="utf-8",
        )
        env_path = dict(os.environ)
        env_path["PATH"] = str(path_bin) + os.pathsep + env_path.get("PATH", "")
        r_sh = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(c_shadow), "--repro-check"],
            cwd=c_shadow,
            env=env_path,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(r_sh.returncode, 0, f"checkout decoy or extensionless/dotted file broke PATH lookup: {r_sh.stdout + r_sh.stderr}")
        self.assertIn("repro identical across two clean builds", r_sh.stdout)

        # Parent repo tracking a regular file inside a newly-initialized child repo still refuses unlink.
        split_parent = self.tmp / "split-parent-repo"
        split_child = split_parent / "split_tool"
        split_b = split_child / "noop_build.py"
        _make_consumer_fixture(split_child, build_command=[sys.executable, str(split_b)])
        split_b.write_text("raise SystemExit(0)\n", encoding="utf-8")
        split_exe = split_child / "build" / "release" / "bin" / "WidgetTool.exe"
        split_exe.write_bytes(b"SPLIT-PARENT-V1")
        for cwd_i, cmd in (
            (split_parent, ["git", "init"]),
            (split_parent, ["git", "config", "user.email", "test@example.com"]),
            (split_parent, ["git", "config", "user.name", "Test"]),
            (split_parent, ["git", "add", "split_tool/build/release/bin/WidgetTool.exe"]),
            (split_child, ["git", "init"]),
        ):
            gp = subprocess.run(cmd, cwd=cwd_i, capture_output=True, text=True, creationflags=creationflags)
            self.assertEqual(gp.returncode, 0, gp.stdout + gp.stderr)
        split_exe.write_bytes(b"SPLIT-LOCAL-EDIT")
        cfg_sp = json.loads((split_child / "conformance.json").read_text(encoding="utf-8"))
        cfg_sp["build_dirs"] = ["scratch_obj"]
        (split_child / "conformance.json").write_text(json.dumps(cfg_sp), encoding="utf-8")
        r_sp = _run_py(CONFORMANCE_SCRIPT, ["--root", str(split_child), "--repro-check"], cwd=self.third_cwd)
        self.assertNotEqual(r_sp.returncode, 0, r_sp.stdout + r_sp.stderr)
        self.assertIn("git-tracked", r_sp.stdout + r_sp.stderr)
        self.assertEqual(split_exe.read_bytes(), b"SPLIT-LOCAL-EDIT")

        # Detached GIT_DIR/GIT_WORK_TREE (no .git inside worktree) refuses destructive cleanup before unlink.
        c_det = self.tmp / "repro-detached-gitdir"
        det_b = c_det / "noop_build.py"
        _make_consumer_fixture(c_det, build_command=[sys.executable, str(det_b)])
        det_b.write_text("raise SystemExit(0)\n", encoding="utf-8")
        det_exe = c_det / "build" / "release" / "bin" / "WidgetTool.exe"
        det_exe.write_bytes(b"DETACHED-LOCAL-EDIT")
        env_det = dict(os.environ)
        env_det["GIT_DIR"] = str(self.tmp / "external.git")
        env_det["GIT_WORK_TREE"] = str(c_det)
        r_det = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(c_det), "--repro-check"],
            cwd=self.third_cwd,
            env=env_det,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertNotEqual(r_det.returncode, 0, r_det.stdout + r_det.stderr)
        self.assertIn("GIT_DIR", r_det.stdout + r_det.stderr)
        self.assertEqual(det_exe.read_bytes(), b"DETACHED-LOCAL-EDIT")

        # Relative GIT_INDEX_FILE (.git/release.index) protects tracked files staged there from third cwd,
        # while untracked outputs with GIT_INDEX_FILE set still succeed.
        c_rel_idx = self.tmp / "repro-rel-alt-index"
        ri_b = c_rel_idx / "ok_build.py"
        _make_consumer_fixture(c_rel_idx, build_command=[sys.executable, str(ri_b)])
        ri_b.write_text(
            "from pathlib import Path\n"
            "p = Path('build/release/bin/WidgetTool.exe')\n"
            "p.parent.mkdir(parents=True, exist_ok=True)\n"
            "p.write_bytes(b'ALT-UNTRACKED-OK')\n",
            encoding="utf-8",
        )
        gp_ri = subprocess.run(["git", "init"], cwd=c_rel_idx, capture_output=True, text=True, creationflags=creationflags)
        self.assertEqual(gp_ri.returncode, 0, gp_ri.stdout + gp_ri.stderr)
        env_ri = dict(os.environ)
        env_ri["GIT_INDEX_FILE"] = ".git/release.index"
        # Untracked build with GIT_INDEX_FILE set succeeds.
        r_ri_ok = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(c_rel_idx), "--repro-check"],
            cwd=self.third_cwd,
            env=env_ri,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(r_ri_ok.returncode, 0, r_ri_ok.stdout + r_ri_ok.stderr)
        # Once staged in relative .git/release.index, local edits are protected from third cwd.
        ri_exe = c_rel_idx / "build" / "release" / "bin" / "WidgetTool.exe"
        gp_add = subprocess.run(
            ["git", "-C", str(c_rel_idx), "add", "build/release/bin/WidgetTool.exe"],
            cwd=self.third_cwd,
            env=env_ri,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(gp_add.returncode, 0, gp_add.stdout + gp_add.stderr)
        ri_exe.write_bytes(b"REL-IDX-LOCAL-EDIT")
        cfg_ri = json.loads((c_rel_idx / "conformance.json").read_text(encoding="utf-8"))
        cfg_ri["build_dirs"] = ["scratch_obj"]
        (c_rel_idx / "conformance.json").write_text(json.dumps(cfg_ri), encoding="utf-8")
        r_ri_bad = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(c_rel_idx), "--repro-check"],
            cwd=self.third_cwd,
            env=env_ri,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertNotEqual(r_ri_bad.returncode, 0, r_ri_bad.stdout + r_ri_bad.stderr)
        self.assertIn("git-tracked", r_ri_bad.stdout + r_ri_bad.stderr)
        self.assertEqual(ri_exe.read_bytes(), b"REL-IDX-LOCAL-EDIT")
        # Same protection when GIT_INDEX_FILE is an absolute path to that alternate index.
        env_ri_abs = dict(os.environ)
        env_ri_abs["GIT_INDEX_FILE"] = str((c_rel_idx / ".git" / "release.index").resolve())
        r_ri_abs = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(c_rel_idx), "--repro-check"],
            cwd=self.third_cwd,
            env=env_ri_abs,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertNotEqual(r_ri_abs.returncode, 0, r_ri_abs.stdout + r_ri_abs.stderr)
        self.assertIn("git-tracked", r_ri_abs.stdout + r_ri_abs.stderr)
        self.assertEqual(ri_exe.read_bytes(), b"REL-IDX-LOCAL-EDIT")

        # Subdirectory consumer inside a larger worktree with relative GIT_INDEX_FILE=release.index in consumer root.
        sub_parent = self.tmp / "sub-rel-idx-parent"
        sub_c = sub_parent / "apps" / "SubApp"
        sub_b = sub_c / "noop_build.py"
        _make_consumer_fixture(sub_c, build_command=[sys.executable, str(sub_b)])
        sub_b.write_text("raise SystemExit(0)\n", encoding="utf-8")
        sub_exe = sub_c / "build" / "release" / "bin" / "WidgetTool.exe"
        sub_exe.write_bytes(b"SUB-REL-V1")
        gp_sp = subprocess.run(["git", "init"], cwd=sub_parent, capture_output=True, text=True, creationflags=creationflags)
        self.assertEqual(gp_sp.returncode, 0, gp_sp.stdout + gp_sp.stderr)
        env_sub_ri = dict(os.environ)
        env_sub_ri["GIT_INDEX_FILE"] = "release.index"
        gp_sadd = subprocess.run(
            ["git", "-C", str(sub_c), "add", "build/release/bin/WidgetTool.exe"],
            cwd=self.third_cwd,
            env=env_sub_ri,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(gp_sadd.returncode, 0, gp_sadd.stdout + gp_sadd.stderr)
        sub_exe.write_bytes(b"SUB-REL-LOCAL-EDIT")
        cfg_sub_ri = json.loads((sub_c / "conformance.json").read_text(encoding="utf-8"))
        cfg_sub_ri["build_dirs"] = ["scratch_obj"]
        (sub_c / "conformance.json").write_text(json.dumps(cfg_sub_ri), encoding="utf-8")
        r_sub_ri = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(sub_c), "--repro-check"],
            cwd=self.third_cwd,
            env=env_sub_ri,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertNotEqual(r_sub_ri.returncode, 0, r_sub_ri.stdout + r_sub_ri.stderr)
        self.assertIn("git-tracked", r_sub_ri.stdout + r_sub_ri.stderr)
        self.assertEqual(sub_exe.read_bytes(), b"SUB-REL-LOCAL-EDIT")

        # External absolute GIT_INDEX_FILE with nested child checkout inside parent repo:
        # (a) Parent stages tool/build/release/bin/WidgetTool.exe in an external temp index, then child gets its own .git ->
        #     cleanup MUST refuse and preserve local edits.
        ext_parent = self.tmp / "ext-abs-idx-parent"
        ext_child = ext_parent / "tool"
        ext_builder = ext_child / "ok_build.py"
        _make_consumer_fixture(ext_child, build_command=[sys.executable, str(ext_builder)])
        ext_builder.write_text(
            "from pathlib import Path\n"
            "obj = Path('scratch_obj/build.obj')\n"
            "obj.parent.mkdir(parents=True, exist_ok=True)\n"
            "obj.write_bytes(b'OBJ')\n"
            "p = Path('build/release/bin/WidgetTool.exe')\n"
            "p.parent.mkdir(parents=True, exist_ok=True)\n"
            "p.write_bytes(b'EXT-CHILD-UNTRACKED-OK')\n",
            encoding="utf-8",
        )
        ext_exe = ext_child / "build" / "release" / "bin" / "WidgetTool.exe"
        ext_exe.write_bytes(b"EXT-PARENT-STAGED-V1")
        gp_ep = subprocess.run(["git", "init"], cwd=ext_parent, capture_output=True, text=True, creationflags=creationflags)
        self.assertEqual(gp_ep.returncode, 0, gp_ep.stdout + gp_ep.stderr)
        ext_parent_idx = self.tmp / "external-parent-staged.index"
        env_ext_staged = dict(os.environ)
        env_ext_staged["GIT_INDEX_FILE"] = str(ext_parent_idx.resolve())
        gp_eadd = subprocess.run(
            ["git", "-C", str(ext_parent), "add", "tool/build/release/bin/WidgetTool.exe"],
            cwd=self.third_cwd,
            env=env_ext_staged,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(gp_eadd.returncode, 0, gp_eadd.stdout + gp_eadd.stderr)
        gp_ec = subprocess.run(["git", "init"], cwd=ext_child, capture_output=True, text=True, creationflags=creationflags)
        self.assertEqual(gp_ec.returncode, 0, gp_ec.stdout + gp_ec.stderr)
        ext_exe.write_bytes(b"EXT-PARENT-LOCAL-EDIT")
        cfg_ext = json.loads((ext_child / "conformance.json").read_text(encoding="utf-8"))
        cfg_ext["build_dirs"] = ["scratch_obj"]
        (ext_child / "conformance.json").write_text(json.dumps(cfg_ext), encoding="utf-8")
        r_ext_staged = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(ext_child), "--repro-check"],
            cwd=self.third_cwd,
            env=env_ext_staged,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertNotEqual(r_ext_staged.returncode, 0, r_ext_staged.stdout + r_ext_staged.stderr)
        self.assertIn("git-tracked", r_ext_staged.stdout + r_ext_staged.stderr)
        self.assertEqual(ext_exe.read_bytes(), b"EXT-PARENT-LOCAL-EDIT")

        # (b) Child stages a previously shipped binary in an external temp index while parent retains the
        #     exact same blob in its object store; even if child's loose blob is pruned, cleanup MUST refuse
        #     and preserve local edits.
        shared_bytes = b"SHARED-SHIPPED-BINARY-V1"
        parent_hist_file = ext_parent / "archived.bin"
        parent_hist_file.write_bytes(shared_bytes)
        gp_ph = subprocess.run(
            ["git", "-C", str(ext_parent), "add", "archived.bin"],
            cwd=self.third_cwd,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(gp_ph.returncode, 0, gp_ph.stdout + gp_ph.stderr)
        ext_exe.write_bytes(shared_bytes)
        ext_child_idx = self.tmp / "external-child-pruned.index"
        env_ext_child = dict(os.environ)
        env_ext_child["GIT_INDEX_FILE"] = str(ext_child_idx.resolve())
        gp_ecadd = subprocess.run(
            ["git", "-C", str(ext_child), "add", "build/release/bin/WidgetTool.exe"],
            cwd=self.third_cwd,
            env=env_ext_child,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(gp_ecadd.returncode, 0, gp_ecadd.stdout + gp_ecadd.stderr)
        gp_ecoid = subprocess.run(
            ["git", "-C", str(ext_child), "ls-files", "-s", "build/release/bin/WidgetTool.exe"],
            env=env_ext_child,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(gp_ecoid.returncode, 0, gp_ecoid.stdout + gp_ecoid.stderr)
        shared_oid = gp_ecoid.stdout.strip().split()[1]
        child_blob = ext_child / ".git" / "objects" / shared_oid[:2] / shared_oid[2:]
        child_blob.chmod(0o666)
        child_blob.unlink()
        ext_exe.write_bytes(b"EXT-CHILD-LOCAL-EDIT-SURVIVES")
        r_ext_child_pruned = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(ext_child), "--repro-check"],
            cwd=self.third_cwd,
            env=env_ext_child,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertNotEqual(r_ext_child_pruned.returncode, 0, r_ext_child_pruned.stdout + r_ext_child_pruned.stderr)
        self.assertIn("git-tracked", r_ext_child_pruned.stdout + r_ext_child_pruned.stderr)
        self.assertEqual(ext_exe.read_bytes(), b"EXT-CHILD-LOCAL-EDIT-SURVIVES")

        # (c) Superproject stores a temporary index inside parent/.git/ and uses it to stage the nested
        #     child's executable -> cleanup MUST refuse and preserve local edits.
        parent_git_tmp_idx = ext_parent / ".git" / "child-release.index"
        env_pgit_idx = dict(os.environ)
        env_pgit_idx["GIT_INDEX_FILE"] = str(parent_git_tmp_idx.resolve())
        gp_pgadd = subprocess.run(
            ["git", "-C", str(ext_child), "add", "build/release/bin/WidgetTool.exe"],
            cwd=self.third_cwd,
            env=env_pgit_idx,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(gp_pgadd.returncode, 0, gp_pgadd.stdout + gp_pgadd.stderr)
        ext_exe.write_bytes(b"PARENT-GITDIR-TMP-IDX-LOCAL-EDIT")
        r_pgit_idx = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(ext_child), "--repro-check"],
            cwd=self.third_cwd,
            env=env_pgit_idx,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertNotEqual(r_pgit_idx.returncode, 0, r_pgit_idx.stdout + r_pgit_idx.stderr)
        self.assertIn("git-tracked", r_pgit_idx.stdout + r_pgit_idx.stderr)
        self.assertEqual(ext_exe.read_bytes(), b"PARENT-GITDIR-TMP-IDX-LOCAL-EDIT")

        # (d) Parent has an unrelated external temp index staging a non-colliding path (parent_only/other.exe)
        #     -> child's untracked build MUST succeed.
        parent_own_exe = ext_parent / "parent_only" / "other.exe"
        parent_own_exe.parent.mkdir(parents=True, exist_ok=True)
        parent_own_exe.write_bytes(b"PARENT-OWN-UNRELATED-BIN")
        ext_unrelated_idx = self.tmp / "external-parent-unrelated.index"
        env_ext_unrel = dict(os.environ)
        env_ext_unrel["GIT_INDEX_FILE"] = str(ext_unrelated_idx.resolve())
        gp_euadd = subprocess.run(
            ["git", "-C", str(ext_parent), "add", "parent_only/other.exe"],
            cwd=self.third_cwd,
            env=env_ext_unrel,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(gp_euadd.returncode, 0, gp_euadd.stdout + gp_euadd.stderr)
        parent_own_exe.unlink()
        r_ext_unrel = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(ext_child), "--repro-check"],
            cwd=self.third_cwd,
            env=env_ext_unrel,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(
            r_ext_unrel.returncode,
            0,
            f"unrelated external parent index falsely blocked child build: {r_ext_unrel.stdout + r_ext_unrel.stderr}",
        )
        self.assertIn("repro identical across two clean builds", r_ext_unrel.stdout)

        # GIT_OBJECT_DIRECTORY + GIT_INDEX_FILE in a single checkout must fail closed and preserve local edits.
        c_objdir = self.tmp / "repro-git-objdir"
        obj_builder = c_objdir / "noop_build.py"
        _make_consumer_fixture(c_objdir, build_command=[sys.executable, str(obj_builder)])
        obj_builder.write_text("raise SystemExit(0)\n", encoding="utf-8")
        obj_exe = c_objdir / "build" / "release" / "bin" / "WidgetTool.exe"
        obj_exe.write_bytes(b"OBJDIR-STAGED-V1")
        gp_oi = subprocess.run(["git", "init"], cwd=c_objdir, capture_output=True, text=True, creationflags=creationflags)
        self.assertEqual(gp_oi.returncode, 0, gp_oi.stdout + gp_oi.stderr)
        alt_objdir = self.tmp / "alt-git-objects"
        alt_objdir.mkdir()
        alt_obj_idx = self.tmp / "alt-obj-staged.index"
        env_objdir = dict(os.environ)
        env_objdir["GIT_OBJECT_DIRECTORY"] = str(alt_objdir.resolve())
        env_objdir["GIT_INDEX_FILE"] = str(alt_obj_idx.resolve())
        gp_oadd = subprocess.run(
            ["git", "-C", str(c_objdir), "add", "build/release/bin/WidgetTool.exe"],
            cwd=self.third_cwd,
            env=env_objdir,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(gp_oadd.returncode, 0, gp_oadd.stdout + gp_oadd.stderr)
        obj_exe.write_bytes(b"OBJDIR-LOCAL-EDIT")
        cfg_obj = json.loads((c_objdir / "conformance.json").read_text(encoding="utf-8"))
        cfg_obj["build_dirs"] = ["scratch_obj"]
        (c_objdir / "conformance.json").write_text(json.dumps(cfg_obj), encoding="utf-8")
        r_objdir = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(c_objdir), "--repro-check"],
            cwd=self.third_cwd,
            env=env_objdir,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertNotEqual(r_objdir.returncode, 0, r_objdir.stdout + r_objdir.stderr)
        self.assertIn("git-tracked", r_objdir.stdout + r_objdir.stderr)
        self.assertEqual(obj_exe.read_bytes(), b"OBJDIR-LOCAL-EDIT")

        # Ordinary checkout with GIT_ALTERNATE_OBJECT_DIRECTORIES set and untracked outputs MUST succeed.
        c_altobj_ok = self.tmp / "repro-alt-objdir-ok"
        ao_builder = c_altobj_ok / "ok_build.py"
        _make_consumer_fixture(c_altobj_ok, build_command=[sys.executable, str(ao_builder)])
        ao_builder.write_text(
            "from pathlib import Path\n"
            "p = Path('build/release/bin/WidgetTool.exe')\n"
            "p.parent.mkdir(parents=True, exist_ok=True)\n"
            "p.write_bytes(b'ALTOBJ-UNTRACKED-OK')\n",
            encoding="utf-8",
        )
        gp_aoi = subprocess.run(["git", "init"], cwd=c_altobj_ok, capture_output=True, text=True, creationflags=creationflags)
        self.assertEqual(gp_aoi.returncode, 0, gp_aoi.stdout + gp_aoi.stderr)
        env_altobj_ok = dict(os.environ)
        env_altobj_ok["GIT_ALTERNATE_OBJECT_DIRECTORIES"] = str(alt_objdir.resolve())
        r_altobj_ok = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(c_altobj_ok), "--repro-check"],
            cwd=self.third_cwd,
            env=env_altobj_ok,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(r_altobj_ok.returncode, 0, r_altobj_ok.stdout + r_altobj_ok.stderr)
        self.assertIn("repro identical across two clean builds", r_altobj_ok.stdout)

        # External GIT_INDEX_FILE with an unrelated GC-pruned blob still protects the staged executable.
        c_pruned = self.tmp / "repro-pruned-blob-idx"
        pr_builder = c_pruned / "noop_build.py"
        _make_consumer_fixture(c_pruned, build_command=[sys.executable, str(pr_builder)])
        pr_builder.write_text("raise SystemExit(0)\n", encoding="utf-8")
        pr_exe = c_pruned / "build" / "release" / "bin" / "WidgetTool.exe"
        pr_exe.write_bytes(b"PRUNED-EXE-STAGED-V1")
        pr_other = c_pruned / "ephemeral.txt"
        pr_other.write_bytes(b"EPHEMERAL-PRUNED-BLOB")
        gp_pi = subprocess.run(["git", "init"], cwd=c_pruned, capture_output=True, text=True, creationflags=creationflags)
        self.assertEqual(gp_pi.returncode, 0, gp_pi.stdout + gp_pi.stderr)
        pr_idx = self.tmp / "external-pruned-blob.index"
        env_pr = dict(os.environ)
        env_pr["GIT_INDEX_FILE"] = str(pr_idx.resolve())
        gp_padd = subprocess.run(
            ["git", "-C", str(c_pruned), "add", "ephemeral.txt", "build/release/bin/WidgetTool.exe"],
            cwd=self.third_cwd,
            env=env_pr,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(gp_padd.returncode, 0, gp_padd.stdout + gp_padd.stderr)
        # Simulate GC pruning ephemeral.txt's loose blob while WidgetTool.exe's blob remains.
        gp_hash = subprocess.run(
            ["git", "-C", str(c_pruned), "hash-object", "ephemeral.txt"],
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(gp_hash.returncode, 0, gp_hash.stdout + gp_hash.stderr)
        eph_oid = gp_hash.stdout.strip()
        eph_obj = c_pruned / ".git" / "objects" / eph_oid[:2] / eph_oid[2:]
        eph_obj.chmod(0o666)
        eph_obj.unlink()
        pr_exe.write_bytes(b"PRUNED-LOCAL-EDIT")
        cfg_pr = json.loads((c_pruned / "conformance.json").read_text(encoding="utf-8"))
        cfg_pr["build_dirs"] = ["scratch_obj"]
        (c_pruned / "conformance.json").write_text(json.dumps(cfg_pr), encoding="utf-8")
        r_pr = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(c_pruned), "--repro-check"],
            cwd=self.third_cwd,
            env=env_pr,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertNotEqual(r_pr.returncode, 0, r_pr.stdout + r_pr.stderr)
        self.assertIn("git-tracked", r_pr.stdout + r_pr.stderr)
        self.assertEqual(pr_exe.read_bytes(), b"PRUNED-LOCAL-EDIT")

        # Even if the staged executable's own loose blob was pruned by GC, cleanup MUST fail closed and preserve edits.
        gp_exehash = subprocess.run(
            ["git", "-C", str(c_pruned), "ls-files", "-s", "build/release/bin/WidgetTool.exe"],
            env=env_pr,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(gp_exehash.returncode, 0, gp_exehash.stdout + gp_exehash.stderr)
        exe_oid = gp_exehash.stdout.strip().split()[1]
        exe_obj = c_pruned / ".git" / "objects" / exe_oid[:2] / exe_oid[2:]
        exe_obj.chmod(0o666)
        exe_obj.unlink()
        r_pr_own = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(c_pruned), "--repro-check"],
            cwd=self.third_cwd,
            env=env_pr,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertNotEqual(r_pr_own.returncode, 0, r_pr_own.stdout + r_pr_own.stderr)
        self.assertIn("git-tracked", r_pr_own.stdout + r_pr_own.stderr)
        self.assertEqual(pr_exe.read_bytes(), b"PRUNED-LOCAL-EDIT")

        # Untracked output inside a consumer checked out as a registered gitlink submodule passes --repro-check.
        sup_git = self.tmp / "superproject-gitlink"
        sub_cons = sup_git / "sub_consumer"
        sub_b = sub_cons / "ok_build.py"
        _make_consumer_fixture(sub_cons, build_command=[sys.executable, str(sub_b)])
        sub_b.write_text(
            "from pathlib import Path\n"
            "p = Path('build/release/bin/WidgetTool.exe')\n"
            "p.parent.mkdir(parents=True, exist_ok=True)\n"
            "p.write_bytes(b'SUBMOD-UNTRACKED-OK')\n",
            encoding="utf-8",
        )
        for cwd_i, cmd in (
            (sup_git, ["git", "init"]),
            (sup_git, ["git", "config", "user.email", "test@example.com"]),
            (sup_git, ["git", "config", "user.name", "Test"]),
            (sub_cons, ["git", "init"]),
            (sub_cons, ["git", "config", "user.email", "test@example.com"]),
            (sub_cons, ["git", "config", "user.name", "Test"]),
            (sub_cons, ["git", "add", "conformance.json"]),
            (sub_cons, ["git", "commit", "-m", "sub init"]),
            (sup_git, ["git", "add", "sub_consumer"]),
        ):
            gp = subprocess.run(cmd, cwd=cwd_i, capture_output=True, text=True, creationflags=creationflags)
            self.assertEqual(gp.returncode, 0, gp.stdout + gp.stderr)
        r_gl = _run_py(CONFORMANCE_SCRIPT, ["--root", str(sub_cons), "--repro-check"], cwd=self.third_cwd)
        self.assertEqual(r_gl.returncode, 0, f"gitlink parent falsely blocked untracked submodule build: {r_gl.stdout + r_gl.stderr}")
        self.assertIn("repro identical across two clean builds", r_gl.stdout)

        # Case-variant tracked executable on Windows: index has WidgetTool.exe, disk/manifest has WIDGETTOOL.EXE.
        c_icase = self.tmp / "repro-tracked-icase"
        ic_builder = c_icase / "noop_build.py"
        _make_consumer_fixture(
            c_icase,
            exe_rel="build/release/bin/WidgetTool.exe",
            build_command=[sys.executable, str(ic_builder)],
        )
        ic_builder.write_text("raise SystemExit(0)\n", encoding="utf-8")
        ic_exe = c_icase / "build" / "release" / "bin" / "WidgetTool.exe"
        ic_exe.write_bytes(b"ICASE-V1")
        for cmd in (
            ["git", "init"],
            ["git", "config", "user.email", "test@example.com"],
            ["git", "config", "user.name", "Test"],
            ["git", "add", "build/release/bin/WidgetTool.exe"],
        ):
            gp = subprocess.run(cmd, cwd=c_icase, capture_output=True, text=True, creationflags=creationflags)
            self.assertEqual(gp.returncode, 0, gp.stdout + gp.stderr)
        # Rename on disk to uppercase and edit locally so disk spelling differs from Git index.
        ic_upper = c_icase / "build" / "release" / "bin" / "WIDGETTOOL.EXE"
        ic_tmp = c_icase / "build" / "release" / "bin" / "WidgetTool.tmp"
        ic_exe.rename(ic_tmp)
        ic_tmp.rename(ic_upper)
        ic_upper.write_bytes(b"ICASE-LOCAL-EDIT")
        cfg_ic = json.loads((c_icase / "conformance.json").read_text(encoding="utf-8"))
        cfg_ic["build_dirs"] = ["scratch_obj"]
        (c_icase / "conformance.json").write_text(json.dumps(cfg_ic), encoding="utf-8")
        r_ic = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c_icase), "--repro-check"], cwd=self.third_cwd)
        self.assertNotEqual(r_ic.returncode, 0, r_ic.stdout + r_ic.stderr)
        self.assertIn("git-tracked", r_ic.stdout + r_ic.stderr)
        self.assertEqual(ic_upper.read_bytes(), b"ICASE-LOCAL-EDIT")

        # Nested git repo (submodule-like) inside consumer: tracked exe inside nested repo is refused before unlink.
        c_sub = self.tmp / "repro-nested-subrepo"
        sub_builder = c_sub / "noop_build.py"
        _make_consumer_fixture(
            c_sub,
            exe_rel="submod/bin/WidgetTool.exe",
            dist_dir_rel="submod/bin",
            build_command=[sys.executable, str(sub_builder)],
        )
        sub_builder.write_text("raise SystemExit(0)\n", encoding="utf-8")
        sub_root = c_sub / "submod"
        sub_exe = sub_root / "bin" / "WidgetTool.exe"
        sub_exe.write_bytes(b"SUBMOD-V1")
        for cwd_i, cmd in (
            (c_sub, ["git", "init"]),
            (sub_root, ["git", "init"]),
            (sub_root, ["git", "config", "user.email", "test@example.com"]),
            (sub_root, ["git", "config", "user.name", "Test"]),
            (sub_root, ["git", "add", "bin/WidgetTool.exe"]),
        ):
            gp = subprocess.run(cmd, cwd=cwd_i, capture_output=True, text=True, creationflags=creationflags)
            self.assertEqual(gp.returncode, 0, gp.stdout + gp.stderr)
        sub_exe.write_bytes(b"SUBMOD-LOCAL-EDIT")
        cfg_sub = json.loads((c_sub / "conformance.json").read_text(encoding="utf-8"))
        cfg_sub["build_dirs"] = ["scratch_obj"]
        (c_sub / "conformance.json").write_text(json.dumps(cfg_sub), encoding="utf-8")
        r_sub = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c_sub), "--repro-check"], cwd=self.third_cwd)
        self.assertNotEqual(r_sub.returncode, 0, r_sub.stdout + r_sub.stderr)
        self.assertIn("git-tracked", r_sub.stdout + r_sub.stderr)
        self.assertEqual(sub_exe.read_bytes(), b"SUBMOD-LOCAL-EDIT")

        # #10: in-checkout junction pointing at a tracked tree is refused without touching tracked files or exe.
        c_junc = self.tmp / "in-checkout-junc"
        builder = c_junc / "noop_build.py"
        _make_consumer_fixture(c_junc, build_command=[sys.executable, str(builder)])
        builder.write_text("raise SystemExit(0)\n", encoding="utf-8")
        tracked = c_junc / "tracked_dir" / "sub" / "keep.txt"
        tracked.parent.mkdir(parents=True, exist_ok=True)
        tracked.write_text("KEEP-VIA-JUNCTION\n", encoding="utf-8")
        exe = c_junc / "build" / "release" / "bin" / "WidgetTool.exe"
        exe.write_bytes(b"KEEP-EXE-JUNC")
        for cmd in (
            ["git", "init"],
            ["git", "config", "user.email", "test@example.com"],
            ["git", "config", "user.name", "Test"],
            ["git", "add", "tracked_dir/sub/keep.txt"],
        ):
            gp = subprocess.run(cmd, cwd=c_junc, capture_output=True, text=True, creationflags=creationflags)
            self.assertEqual(gp.returncode, 0, gp.stdout + gp.stderr)
        alias = c_junc / "build_alias"
        mk = subprocess.run(
            ["cmd", "/c", "mklink", "/J", str(alias), str(c_junc / "tracked_dir")],
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(mk.returncode, 0, mk.stdout + mk.stderr)
        try:
            cfg = json.loads((c_junc / "conformance.json").read_text(encoding="utf-8"))
            cfg["build_dirs"] = ["build_alias/sub"]
            (c_junc / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
            r = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c_junc), "--repro-check"], cwd=self.third_cwd)
            self.assertNotEqual(r.returncode, 0, f"in-checkout junction accepted: {r.stdout + r.stderr}")
            self.assertIn("junction", (r.stdout + r.stderr).lower())
            self.assertEqual(tracked.read_text(encoding="utf-8"), "KEEP-VIA-JUNCTION\n")
            self.assertEqual(exe.read_bytes(), b"KEEP-EXE-JUNC")
        finally:
            if alias.exists():
                os.rmdir(alias)

    def test_repro_check_refuses_stale_or_omitted_build_dirs_for_active_tree(self) -> None:
        # Chain 3 plan review #1: if build_command builds into out/release (reusing cached.obj)
        # while build_dirs is omitted or points to stale build/release, --repro-check must refuse.
        c = self.tmp / "repro-stale-bdirs"
        builder = c / "build_out_release.py"
        _make_consumer_fixture(c, build_command=[sys.executable, str(builder)])
        # Builder writes cached intermediate into out/release/cached.obj and copies it into exe.
        builder.write_text(
            "from pathlib import Path\n"
            "cache = Path('out/release/cached.obj')\n"
            "cache.parent.mkdir(parents=True, exist_ok=True)\n"
            "if not cache.exists():\n"
            "    cache.write_bytes(b'CACHED-OBJ-V1')\n"
            "exe = Path('out/release/WidgetTool.exe')\n"
            "exe.write_bytes(cache.read_bytes())\n",
            encoding="utf-8",
        )
        cfg = json.loads((c / "conformance.json").read_text(encoding="utf-8"))
        cfg["tools"]["WidgetTool"]["exe"] = "out/release/WidgetTool.exe"
        cfg["tools"]["WidgetTool"]["dist_dir"] = "out/release"
        cfg["tools"]["WidgetTool"]["shipped"] = ["out/release/WidgetTool.exe"]
        # Case A: build_dirs omitted (defaults to build/release, build/debug which stay empty).
        cfg.pop("build_dirs", None)
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_omit = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--repro-check"], cwd=self.third_cwd)
        self.assertNotEqual(r_omit.returncode, 0, f"omitted build_dirs accepted: {r_omit.stdout + r_omit.stderr}")
        self.assertIn("build_dirs", r_omit.stdout + r_omit.stderr)

        # Case B: stale build_dirs pointing to build/release while active build uses out/release.
        cfg["build_dirs"] = ["build/release"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_stale = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--repro-check"], cwd=self.third_cwd)
        self.assertNotEqual(r_stale.returncode, 0, f"stale build_dirs accepted: {r_stale.stdout + r_stale.stderr}")
        self.assertIn("build_dirs", r_stale.stdout + r_stale.stderr)

        # Case C: build_dirs updated to out/release -> succeeds and regenerates cached.obj each run.
        cfg["build_dirs"] = ["out/release"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_ok = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--repro-check"], cwd=self.third_cwd)
        self.assertEqual(r_ok.returncode, 0, r_ok.stdout + r_ok.stderr)
        self.assertIn("repro identical across two clean builds", r_ok.stdout)

        # Case D (Round 1 #1): cached.obj in out/release while exe is staged in build/release/bin -> refused!
        c_stage = self.tmp / "repro-staged-outside-interm"
        b_stage = c_stage / "build_staged.py"
        _make_consumer_fixture(c_stage, build_command=[sys.executable, "-B", str(b_stage)])
        b_stage.write_text(
            "from pathlib import Path\n"
            "cache = Path('out/release/cached.obj')\n"
            "cache.parent.mkdir(parents=True, exist_ok=True)\n"
            "if not cache.exists():\n"
            "    cache.write_bytes(b'STAGED-OBJ-V1')\n"
            "exe = Path('build/release/bin/WidgetTool.exe')\n"
            "exe.parent.mkdir(parents=True, exist_ok=True)\n"
            "exe.write_bytes(cache.read_bytes())\n",
            encoding="utf-8",
        )
        r_stage = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c_stage), "--repro-check"], cwd=self.third_cwd)
        self.assertNotEqual(r_stage.returncode, 0, f"outside cached.obj accepted: {r_stage.stdout + r_stage.stderr}")
        self.assertIn("cached.obj", r_stage.stdout + r_stage.stderr)

        # Case E (Round 1 #7 & #8): python -B is not parsed as CMake -B, and explicit
        # build_dirs: ["build/release", "build/debug"] succeeds on a Release-only build.
        cfg_s = json.loads((c_stage / "conformance.json").read_text(encoding="utf-8"))
        cfg_s["build_dirs"] = ["build/release", "build/debug"]
        (c_stage / "conformance.json").write_text(json.dumps(cfg_s), encoding="utf-8")
        # Remove out/release and build inside build/release instead.
        shutil.rmtree(c_stage / "out", ignore_errors=True)
        b_stage.write_text(
            "from pathlib import Path\n"
            "obj = Path('build/release/main.obj')\n"
            "obj.parent.mkdir(parents=True, exist_ok=True)\n"
            "obj.write_bytes(b'OBJ')\n"
            "exe = Path('build/release/bin/WidgetTool.exe')\n"
            "exe.parent.mkdir(parents=True, exist_ok=True)\n"
            "exe.write_bytes(b'REL-ONLY-OK')\n",
            encoding="utf-8",
        )
        r_rel_only = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c_stage), "--repro-check"], cwd=self.third_cwd)
        self.assertEqual(r_rel_only.returncode, 0, r_rel_only.stdout + r_rel_only.stderr)
        self.assertIn("repro identical across two clean builds", r_rel_only.stdout)

    def test_git_metadata_paths_refused_on_exe_and_shipped_before_cleanup(self) -> None:
        # Chain 3 plan review #2 + Round 1 #3: malformed manifest pointing exe/shipped inside .git
        # or debug_exe into a separate-git-dir is refused during ordinary config loading before any cleanup.
        creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
        c = self.tmp / "git-meta-exe"
        builder = c / "noop.py"
        _make_consumer_fixture(c, build_command=[sys.executable, str(builder)])
        builder.write_text("raise SystemExit(0)\n", encoding="utf-8")
        existing_build = c / "build" / "release" / "bin" / "WidgetTool.exe"
        existing_build.write_bytes(b"EXISTING-BUILD-KEEP")
        gp = subprocess.run(["git", "init"], cwd=c, capture_output=True, text=True, creationflags=creationflags)
        self.assertEqual(gp.returncode, 0, gp.stdout + gp.stderr)
        head_before = (c / ".git" / "HEAD").read_bytes()
        cfg = json.loads((c / "conformance.json").read_text(encoding="utf-8"))
        cfg["tools"]["WidgetTool"]["exe"] = ".git/HEAD"
        cfg["tools"]["WidgetTool"]["dist_dir"] = ".git"
        cfg["tools"]["WidgetTool"]["shipped"] = [".git/HEAD"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--repro-check"], cwd=self.third_cwd)
        self.assertNotEqual(r.returncode, 0, f".git exe accepted: {r.stdout + r.stderr}")
        self.assertIn(".git", r.stdout + r.stderr)
        self.assertEqual((c / ".git" / "HEAD").read_bytes(), head_before)
        self.assertEqual(existing_build.read_bytes(), b"EXISTING-BUILD-KEEP")

        # Round 1 #3: separate-git-dir inside consumer root targeted by debug_exe is refused by load_conformance_config.
        c_sep = self.tmp / "sep-git-dir-debug"
        _make_consumer_fixture(c_sep)
        sep_dir = c_sep / "repo_meta"
        gp2 = subprocess.run(
            ["git", "init", f"--separate-git-dir={sep_dir}"],
            cwd=c_sep,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(gp2.returncode, 0, gp2.stdout + gp2.stderr)
        cfg2 = json.loads((c_sep / "conformance.json").read_text(encoding="utf-8"))
        cfg2["tools"]["WidgetTool"]["debug_exe"] = "repo_meta/HEAD"
        (c_sep / "conformance.json").write_text(json.dumps(cfg2), encoding="utf-8")
        with self.assertRaises(cc.ConfigError) as ctx:
            cc.load_conformance_config(c_sep)
        self.assertIn("Git metadata", str(ctx.exception))

    def test_cmake_inventory_follows_add_subdirectory_and_ignores_comments(self) -> None:
        # Chain 3 plan review #3: nested add_subdirectory target must fail by name when unregistered,
        # and a commented-out add_executable must not satisfy inventory even if a stale binary exists.
        def _refresh_inputs(root: Path, res_path: Path) -> None:
            ratchet = _CONF_MOD.load_ratchet(root)
            h = ratchet.input_manifest(root)
            data = json.loads(res_path.read_text(encoding="utf-8"))
            data["inputs_sha256"] = h
            data["build_inputs_sha256"] = h
            res_path.write_text(json.dumps(data), encoding="utf-8")

        c_sub = self.tmp / "cmake-nested-subdir"
        sub_log, sub_res = _make_consumer_fixture(c_sub)
        (c_sub / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\n"
            "project(WidgetTool LANGUAGES CXX)\n"
            "add_executable(WidgetTool WIN32 src/main.cpp)\n"
            'add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/extra_tool")\n',
            encoding="utf-8",
        )
        (c_sub / "extra_tool").mkdir(parents=True, exist_ok=True)
        (c_sub / "extra_tool" / "helper.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
        (c_sub / "extra_tool" / "CMakeLists.txt").write_text(
            "add_executable(HiddenHelper WIN32 helper.cpp)\n",
            encoding="utf-8",
        )
        _refresh_inputs(c_sub, sub_res)
        r_sub = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c_sub), "--tidy-log", str(sub_log), "--tidy-result", str(sub_res)],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_sub.returncode, 0, r_sub.stdout + r_sub.stderr)
        self.assertIn("HiddenHelper", r_sub.stdout + r_sub.stderr)

        # Commented-out add_executable and if(FALSE) block with stale binary must fail by target name.
        c_cmt = self.tmp / "cmake-commented-target"
        cmt_log, cmt_res = _make_consumer_fixture(c_cmt)
        (c_cmt / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\n"
            "project(WidgetTool LANGUAGES CXX)\n"
            "# add_executable(WidgetTool WIN32 src/main.cpp)\n"
            "if(FALSE)\n"
            "  add_executable(WidgetTool WIN32 src/main.cpp)\n"
            "endif()\n",
            encoding="utf-8",
        )
        _refresh_inputs(c_cmt, cmt_res)
        r_cmt = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c_cmt), "--tidy-log", str(cmt_log), "--tidy-result", str(cmt_res)],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_cmt.returncode, 0, r_cmt.stdout + r_cmt.stderr)
        self.assertIn("WidgetTool", r_cmt.stdout + r_cmt.stderr)
        self.assertIn("no CMake file declares", r_cmt.stdout + r_cmt.stderr)

        # Completion Gap 1 + Reconcile 1 #1: reassigned variable add_subdirectory(${tool_dir})
        # configures BOTH first and second directories, catching unregistered executable in first.
        c_var = self.tmp / "cmake-var-subdir-and-else"
        var_log, var_res = _make_consumer_fixture(c_var)
        (c_var / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\n"
            "project(WidgetTool LANGUAGES CXX)\n"
            "add_executable(WidgetTool WIN32 src/main.cpp)\n"
            "set(tool_dir first_tool)\n"
            "add_subdirectory(${tool_dir})\n"
            "set(tool_dir second_tool)\n"
            "add_subdirectory(${tool_dir})\n",
            encoding="utf-8",
        )
        (c_var / "first_tool").mkdir(parents=True, exist_ok=True)
        (c_var / "first_tool" / "f.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
        (c_var / "first_tool" / "CMakeLists.txt").write_text(
            "add_executable(FirstTool WIN32 f.cpp)\n",
            encoding="utf-8",
        )
        (c_var / "second_tool").mkdir(parents=True, exist_ok=True)
        (c_var / "second_tool" / "CMakeLists.txt").write_text(
            "# helper library only\n",
            encoding="utf-8",
        )
        _refresh_inputs(c_var, var_res)
        r_var = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c_var), "--tidy-log", str(var_log), "--tidy-result", str(var_res)],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_var.returncode, 0, r_var.stdout + r_var.stderr)
        self.assertIn("FirstTool", r_var.stdout + r_var.stderr)

        # Reconcile 1 #4: option OFF catches else() executable; option ON accepts consumer without flagging inactive else().
        c_else = self.tmp / "cmake-dynamic-else"
        else_log, else_res = _make_consumer_fixture(c_else)
        (c_else / "e.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
        (c_else / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\n"
            "project(WidgetTool LANGUAGES CXX)\n"
            "add_executable(WidgetTool WIN32 src/main.cpp)\n"
            "option(USE_ALT \"use primary\" OFF)\n"
            "if(USE_ALT)\n"
            "  # primary branch\n"
            "else()\n"
            "  add_executable(ElseHelper WIN32 e.cpp)\n"
            "endif()\n",
            encoding="utf-8",
        )
        _refresh_inputs(c_else, else_res)
        r_else = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c_else), "--tidy-log", str(else_log), "--tidy-result", str(else_res)],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_else.returncode, 0, r_else.stdout + r_else.stderr)
        self.assertIn("ElseHelper", r_else.stdout + r_else.stderr)

        _configure_cmake_tree(c_else, c_else / "build" / "release", build_type="Release", extra_args=["-DUSE_ALT=ON"])
        _refresh_inputs(c_else, else_res)
        r_else_on = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c_else), "--tidy-log", str(else_log), "--tidy-result", str(else_res)],
            cwd=self.third_cwd,
        )
        self.assertEqual(r_else_on.returncode, 0, r_else_on.stdout + r_else_on.stderr)

    def _configure_cmake_tree(
        self,
        src_dir: Path,
        build_dir: Path,
        build_type: str = "Release",
        extra_args: list[str] | tuple[str, ...] = (),
    ) -> None:
        cmake_exe = SDK_ROOT / "reskit" / "cmake" / "bin" / "cmake.exe"
        ninja_exe = SDK_ROOT / "reskit" / "ninja" / "ninja.exe"
        cxx_exe = SDK_ROOT / "reskit" / "llvm-mingw" / "bin" / "clang++.exe"
        cmd = [
            str(cmake_exe),
            "-S",
            str(src_dir),
            "-B",
            str(build_dir),
            "-G",
            "Ninja",
            f"-DCMAKE_MAKE_PROGRAM={ninja_exe.as_posix()}",
            f"-DCMAKE_CXX_COMPILER={cxx_exe.as_posix()}",
            "-DCMAKE_CXX_COMPILER_WORKS=1",
            f"-DCMAKE_BUILD_TYPE={build_type}",
            *extra_args,
        ]
        creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
        proc = subprocess.run(cmd, cwd=src_dir, capture_output=True, text=True, creationflags=creationflags)
        self.assertEqual(proc.returncode, 0, f"cmake configure failed:\n{proc.stdout}\n{proc.stderr}")

    def test_test_artifacts_must_match_declared_cmake_test_targets(self) -> None:
        # Chain 3 plan review #4: ordinary runtime/distribution files cannot hide in test_artifacts.
        c = self.tmp / "test-artifacts-scope"
        ta_log, ta_res = _make_consumer_fixture(c)
        dist = c / "build" / "release" / "bin"
        (c / "src" / "main.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
        # Case A: non-binary distribution file listed in test_artifacts -> refused by config loader.
        (dist / "extra.txt").write_text("not a test\n", encoding="utf-8")
        cfg = json.loads((c / "conformance.json").read_text(encoding="utf-8"))
        cfg["test_artifacts"] = ["build/release/bin/extra.txt"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_txt = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c), "--tidy-log", str(ta_log), "--tidy-result", str(ta_res)],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_txt.returncode, 0, r_txt.stdout + r_txt.stderr)
        self.assertIn("test_artifacts", r_txt.stdout + r_txt.stderr)
        (dist / "extra.txt").unlink()

        # Set up real configured Release build tree (codemodel-v2) for test_artifacts verification.
        (c / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\n"
            "project(WidgetTool LANGUAGES CXX)\n"
            'set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")\n'
            "add_executable(WidgetTool WIN32 src/main.cpp)\n",
            encoding="utf-8",
        )
        rel_bdir = c / "build" / "release"
        self._configure_cmake_tree(c, rel_bdir)
        ratchet = _CONF_MOD.load_ratchet(c)
        res_data = json.loads(ta_res.read_text(encoding="utf-8"))

        def _sync_hashes() -> None:
            h = ratchet.input_manifest(c)
            res_data["inputs_sha256"] = h
            res_data["build_inputs_sha256"] = h
            ta_res.write_text(json.dumps(res_data), encoding="utf-8")

        _sync_hashes()

        # Case B: unregistered runtime DLL listed in test_artifacts without a CMake test target -> refused by name.
        (dist / "runtime_helper.dll").write_bytes(b"FAKE-DLL")
        cfg["test_artifacts"] = ["build/release/bin/runtime_helper.dll"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_dll = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c), "--tidy-log", str(ta_log), "--tidy-result", str(ta_res)],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_dll.returncode, 0, r_dll.stdout + r_dll.stderr)
        self.assertIn("runtime_helper.dll", r_dll.stdout + r_dll.stderr)
        self.assertIn("declared CMake test target", r_dll.stdout + r_dll.stderr)

        # Case C: unreferenced tests/CMakeLists.txt (not included via add_subdirectory) is NOT trusted (Round 1 #9).
        (dist / "runtime_helper.dll").unlink()
        (dist / "widget_tests.exe").write_bytes(b"TEST-EXE")
        (dist / "widget_hook.dll").write_bytes(b"TEST-HOOK-DLL")
        (c / "tests").mkdir(parents=True, exist_ok=True)
        (c / "tests" / "main.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
        (c / "tests" / "hook.cpp").write_text("int hook() { return 1; }\n", encoding="utf-8")
        (c / "tests" / "CMakeLists.txt").write_text(
            "add_executable(widget_tests main.cpp)\n"
            "option(TEST_HOOK_SHARED \"shared\" ON)\n"
            "if(TEST_HOOK_SHARED)\n"
            "  add_library(widget_hook SHARED hook.cpp)\n"
            "  set_target_properties(widget_hook PROPERTIES PREFIX \"\")\n"
            "else()\n"
            "  add_library(widget_hook STATIC hook.cpp)\n"
            "endif()\n",
            encoding="utf-8",
        )
        cfg["test_artifacts"] = [
            "build/release/bin/widget_tests.exe",
            "build/release/bin/widget_hook.dll",
        ]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_unref = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c), "--tidy-log", str(ta_log), "--tidy-result", str(ta_res)],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_unref.returncode, 0, r_unref.stdout + r_unref.stderr)
        self.assertIn("widget_tests.exe", r_unref.stdout + r_unref.stderr)

        # Case D: configured Release build tree (codemodel-v2) accepts matching kinds and rejects swapped extensions (Round 1 #2).
        (c / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\n"
            "project(WidgetTool LANGUAGES CXX)\n"
            'set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")\n'
            "add_executable(WidgetTool WIN32 src/main.cpp)\n"
            "add_subdirectory(tests)\n",
            encoding="utf-8",
        )
        _sync_hashes()
        r_ok = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c), "--tidy-log", str(ta_log), "--tidy-result", str(ta_res)],
            cwd=self.third_cwd,
        )
        self.assertEqual(r_ok.returncode, 0, r_ok.stdout + r_ok.stderr)

        # Swapped extensions (.dll for test exe, .exe for test lib) must fail!
        (dist / "widget_tests.dll").write_bytes(b"SWAPPED-DLL")
        (dist / "widget_hook.exe").write_bytes(b"SWAPPED-EXE")
        cfg["test_artifacts"] = [
            "build/release/bin/widget_tests.dll",
            "build/release/bin/widget_hook.exe",
        ]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_swap = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c), "--tidy-log", str(ta_log), "--tidy-result", str(ta_res)],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_swap.returncode, 0, r_swap.stdout + r_swap.stderr)
        self.assertIn("matching kind", r_swap.stdout + r_swap.stderr)

        # Completion Gap 2 + Reconcile 1 #2: switching test helper from SHARED to STATIC
        # while leaving stale .dll in dist_dir must fail!
        (dist / "widget_tests.dll").unlink()
        (dist / "widget_hook.exe").unlink()
        self._configure_cmake_tree(c, rel_bdir, extra_args=["-DTEST_HOOK_SHARED=OFF"])
        cfg["test_artifacts"] = [
            "build/release/bin/widget_tests.exe",
            "build/release/bin/widget_hook.dll",
        ]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_static = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c), "--tidy-log", str(ta_log), "--tidy-result", str(ta_res)],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_static.returncode, 0, r_static.stdout + r_static.stderr)
        self.assertIn("widget_hook.dll", r_static.stdout + r_static.stderr)

        # Reconcile 1 #6: SHARED test library produced in Release accepts widget_hook.dll.
        self._configure_cmake_tree(c, rel_bdir, extra_args=["-DTEST_HOOK_SHARED=ON"])
        r_bsl = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c), "--tidy-log", str(ta_log), "--tidy-result", str(ta_res)],
            cwd=self.third_cwd,
        )
        self.assertEqual(r_bsl.returncode, 0, r_bsl.stdout + r_bsl.stderr)

        # Reconcile 1 #5: unreferenced test directory's DLL is never exempted.
        (dist / "stray_unreferenced_hook.dll").write_bytes(b"STRAY-HOOK")
        (c / "unreferenced_pkg" / "tests").mkdir(parents=True, exist_ok=True)
        (c / "unreferenced_pkg" / "tests" / "CMakeLists.txt").write_text(
            "add_library(stray_unreferenced_hook SHARED s.cpp)\n",
            encoding="utf-8",
        )
        cfg["test_artifacts"] = [
            "build/release/bin/widget_tests.exe",
            "build/release/bin/widget_hook.dll",
            "build/release/bin/stray_unreferenced_hook.dll",
        ]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_unrel_test = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c), "--tidy-log", str(ta_log), "--tidy-result", str(ta_res)],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_unrel_test.returncode, 0, r_unrel_test.stdout + r_unrel_test.stderr)
        self.assertIn("stray_unreferenced_hook.dll", r_unrel_test.stdout + r_unrel_test.stderr)

    def test_cmake_codemodel_file_api_out_release_cache_overrides_and_fail_closed(self) -> None:
        # Real CMake File API codemodel-v2 coverage across #1-#14:
        # - Debug/RelWithDebInfo/Debug-only multi-config/unnamed trees skipped in favor of Release;
        # - Multiple Release trees require release_build_dir (no mtime or directory-prefix guessing);
        # - Unconditional codemodel-v2 refresh even when CMakeFiles/ was removed and inputs have older archive mtime;
        # - Symlink/junction/hard-link query marker refusal + concurrent FileExistsError handling;
        # - Missing target reply fail-closed; exact produced artifact paths; fallback src/builders preservation.
        c = self.tmp / "codemodel-out-release"
        log_p, res_p = _make_consumer_fixture(
            c,
            exe_rel="dist/WidgetTool.exe",
            debug_exe_rel="out/debug/WidgetTool.exe",
            dist_dir_rel="dist",
            configure_cmake=False,
        )
        cfg = json.loads((c / "conformance.json").read_text(encoding="utf-8"))
        cfg["build_dirs"] = ["out/debug", "out/release"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")

        (c / "src" / "main.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
        (c / "src" / "else.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
        (c / "src" / "builders").mkdir(parents=True, exist_ok=True)
        (c / "src" / "builders" / "b.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
        (c / "src" / "builders" / "CMakeLists.txt").write_text(
            "add_executable(BuildHelper WIN32 b.cpp)\n",
            encoding="utf-8",
        )
        (c / "tests").mkdir(parents=True, exist_ok=True)
        (c / "tests" / "hook.cpp").write_text("int hook() { return 1; }\n", encoding="utf-8")
        (c / "tests" / "CMakeLists.txt").write_text(
            "option(TEST_HOOK_SHARED \"shared\" ON)\n"
            "option(RENAME_HOOK \"rename\" OFF)\n"
            "if(TEST_HOOK_SHARED)\n"
            "  add_library(widget_hook SHARED hook.cpp)\n"
            '  set_target_properties(widget_hook PROPERTIES PREFIX "" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/dist")\n'
            "  if(RENAME_HOOK)\n"
            "    set_target_properties(widget_hook PROPERTIES OUTPUT_NAME renamed_hook)\n"
            "  endif()\n"
            "else()\n"
            "  add_library(widget_hook STATIC hook.cpp)\n"
            "endif()\n",
            encoding="utf-8",
        )
        (c / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\n"
            "project(WidgetTool LANGUAGES CXX)\n"
            'set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/dist")\n'
            "add_executable(WidgetTool WIN32 src/main.cpp)\n"
            "option(BUILD_HELPER \"helper\" OFF)\n"
            "option(USE_ALT \"alt\" OFF)\n"
            "if(BUILD_HELPER)\n"
            "  add_subdirectory(src/builders)\n"
            "endif()\n"
            "if(NOT USE_ALT)\n"
            "  add_executable(ElseHelper WIN32 src/else.cpp)\n"
            "endif()\n"
            "add_subdirectory(tests)\n",
            encoding="utf-8",
        )

        ratchet = _CONF_MOD.load_ratchet(c)

        def _sync_hashes() -> None:
            h = ratchet.input_manifest(c)
            rd = json.loads(res_p.read_text(encoding="utf-8"))
            rd["inputs_sha256"] = h
            rd["build_inputs_sha256"] = h
            res_p.write_text(json.dumps(rd), encoding="utf-8")

        _sync_hashes()
        dbg_dir = c / "out" / "debug"
        bdir = c / "out" / "release"
        # Conflicting Debug tree listed FIRST in build_dirs (enables ElseHelper and SHARED widget_hook).
        self._configure_cmake_tree(c, dbg_dir, build_type="Debug", extra_args=["-DUSE_ALT=OFF", "-DTEST_HOOK_SHARED=ON"])

        # #1 + #9: cache-enabled optional executable under src/builders is caught by name!
        self._configure_cmake_tree(c, bdir, build_type="Release", extra_args=["-DBUILD_HELPER=ON", "-DUSE_ALT=ON", "-DTEST_HOOK_SHARED=OFF"])
        r1 = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r1.returncode, 0, r1.stdout + r1.stderr)
        self.assertIn("BuildHelper", r1.stdout + r1.stderr)

        # #4 + #6: USE_ALT=ON omits ElseHelper, Debug-first tree is skipped, and Release SHARED produces dist/widget_hook.dll -> PASS!
        (c / "dist" / "widget_hook.dll").write_bytes(b"SHARED-HOOK")
        cfg["test_artifacts"] = ["dist/widget_hook.dll"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        self._configure_cmake_tree(c, bdir, build_type="Release", extra_args=["-DBUILD_HELPER=OFF", "-DUSE_ALT=ON", "-DTEST_HOOK_SHARED=ON"])
        r46 = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertEqual(r46.returncode, 0, r46.stdout + r46.stderr)

        # #8 (Reconcile 3): libwidget_hook.dll must NOT match dist/widget_hook.dll!
        (c / "dist" / "libwidget_hook.dll").write_bytes(b"STALE-LIB-PREFIX")
        cfg["test_artifacts"] = ["dist/widget_hook.dll", "dist/libwidget_hook.dll"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r8_lib = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r8_lib.returncode, 0, r8_lib.stdout + r8_lib.stderr)
        self.assertIn("libwidget_hook.dll", r8_lib.stdout + r8_lib.stderr)
        (c / "dist" / "libwidget_hook.dll").unlink()
        cfg["test_artifacts"] = ["dist/widget_hook.dll"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")

        # #2: Release switches widget_hook to STATIC while Debug has SHARED -> FAIL naming widget_hook.dll!
        self._configure_cmake_tree(c, bdir, build_type="Release", extra_args=["-DBUILD_HELPER=OFF", "-DUSE_ALT=ON", "-DTEST_HOOK_SHARED=OFF"])
        r2 = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r2.returncode, 0, r2.stdout + r2.stderr)
        self.assertIn("widget_hook.dll", r2.stdout + r2.stderr)

        # #8: OUTPUT_NAME changed to renamed_hook -> former widget_hook.dll is NOT exempted by logical target name!
        self._configure_cmake_tree(c, bdir, build_type="Release", extra_args=["-DBUILD_HELPER=OFF", "-DUSE_ALT=ON", "-DTEST_HOOK_SHARED=ON", "-DRENAME_HOOK=ON"])
        r8 = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r8.returncode, 0, r8.stdout + r8.stderr)
        self.assertIn("widget_hook.dll", r8.stdout + r8.stderr)

        # Restore SHARED widget_hook.dll in Release -> PASS.
        self._configure_cmake_tree(c, bdir, build_type="Release", extra_args=["-DBUILD_HELPER=OFF", "-DUSE_ALT=ON", "-DTEST_HOOK_SHARED=ON", "-DRENAME_HOOK=OFF"])
        r_ok_pre10 = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertEqual(r_ok_pre10.returncode, 0, r_ok_pre10.stdout + r_ok_pre10.stderr)

        # #7/#15: with a valid cached Release reply still on disk, a failed CMake refresh MUST refuse via CLI!
        old_tests_cm = (c / "tests" / "CMakeLists.txt").read_text(encoding="utf-8")
        (c / "tests" / "CMakeLists.txt").write_text('message(FATAL_ERROR "broken configure")\n', encoding="utf-8")
        _sync_hashes()
        r7_fail_refresh = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r7_fail_refresh.returncode, 0, r7_fail_refresh.stdout + r7_fail_refresh.stderr)
        self.assertIn("CMake File API refresh failed", r7_fail_refresh.stdout + r7_fail_refresh.stderr)
        (c / "tests" / "CMakeLists.txt").write_text(old_tests_cm, encoding="utf-8")
        _sync_hashes()

        # #10 (Reconcile 10): partially cleaned build tree (CMakeFiles/ removed) + archive-restored older
        # tests/CMakeLists.txt switching widget_hook to STATIC MUST STILL refresh codemodel-v2 and refuse widget_hook.dll!
        shutil.rmtree(bdir / "CMakeFiles")
        (c / "tests" / "CMakeLists.txt").write_text("add_library(widget_hook STATIC hook.cpp)\n", encoding="utf-8")
        past_t = (bdir / "CMakeCache.txt").stat().st_mtime - 120.0
        os.utime(c / "tests" / "CMakeLists.txt", (past_t, past_t))
        _sync_hashes()
        r10_partial = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r10_partial.returncode, 0, r10_partial.stdout + r10_partial.stderr)
        self.assertIn("widget_hook.dll", r10_partial.stdout + r10_partial.stderr)
        (c / "tests" / "CMakeLists.txt").write_text(old_tests_cm, encoding="utf-8")
        _sync_hashes()
        self._configure_cmake_tree(c, bdir, build_type="Release", extra_args=["-DBUILD_HELPER=OFF", "-DUSE_ALT=ON", "-DTEST_HOOK_SHARED=ON", "-DRENAME_HOOK=OFF"])

        # #11 + #12: multi-config Debug-only AND single-config RelWithDebInfo are both skipped in favor of Release!
        (dbg_dir / "CMakeCache.txt").write_text(
            f"CMAKE_HOME_DIRECTORY:INTERNAL={c.resolve().as_posix()}\nCMAKE_CONFIGURATION_TYPES:STRING=Debug\n",
            encoding="utf-8",
        )
        rwdi_dir = c / "out" / "relwithdebinfo"
        rwdi_dir.mkdir(parents=True, exist_ok=True)
        (rwdi_dir / "CMakeCache.txt").write_text(
            f"CMAKE_HOME_DIRECTORY:INTERNAL={c.resolve().as_posix()}\nCMAKE_BUILD_TYPE:STRING=RelWithDebInfo\n",
            encoding="utf-8",
        )
        cfg["build_dirs"] = ["out/debug", "out/relwithdebinfo", "out/release"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r11 = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertEqual(r11.returncode, 0, r11.stdout + r11.stderr)

        # #1/#2/#4/#6: old Release tree reconfigured MORE RECENTLY than active Release tree:
        # - Without release_build_dir -> fails closed naming release_build_dir (even if exe is inside old_rel/bin).
        # - With release_build_dir="out/release" -> selects out/release deterministically!
        old_rel = c / "out" / "release_old"
        self._configure_cmake_tree(c, old_rel, build_type="Release", extra_args=["-DBUILD_HELPER=OFF", "-DUSE_ALT=OFF", "-DTEST_HOOK_SHARED=OFF"])
        newer_t = (bdir / "CMakeCache.txt").stat().st_mtime + 60.0
        os.utime(old_rel / "CMakeCache.txt", (newer_t, newer_t))
        cfg["build_dirs"] = ["out/release_old", "out/release"]
        cfg.pop("release_build_dir", None)
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_ambig = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_ambig.returncode, 0, r_ambig.stdout + r_ambig.stderr)
        self.assertIn("release_build_dir", r_ambig.stdout + r_ambig.stderr)
        old_bin = old_rel / "bin"
        old_bin.mkdir(parents=True, exist_ok=True)
        shutil.copy2(c / "dist" / "WidgetTool.exe", old_bin / "WidgetTool.exe")
        cfg_old_exe = json.loads(json.dumps(cfg))
        cfg_old_exe["tools"]["WidgetTool"]["exe"] = "out/release_old/bin/WidgetTool.exe"
        cfg_old_exe["tools"]["WidgetTool"]["dist_dir"] = "out/release_old/bin"
        cfg_old_exe["tools"]["WidgetTool"]["shipped"] = ["out/release_old/bin/WidgetTool.exe"]
        (c / "conformance.json").write_text(json.dumps(cfg_old_exe), encoding="utf-8")
        r_ambig_pfx = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_ambig_pfx.returncode, 0, r_ambig_pfx.stdout + r_ambig_pfx.stderr)
        self.assertIn("release_build_dir", r_ambig_pfx.stdout + r_ambig_pfx.stderr)
        shutil.rmtree(old_bin)
        cfg["release_build_dir"] = "out/release"
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_mig_ok = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertEqual(r_mig_ok.returncode, 0, r_mig_ok.stdout + r_mig_ok.stderr)
        # Stale release_build_dir (missing CMakeCache.txt or non-Release Debug tree) MUST fail closed naming release_build_dir (#4).
        cfg["release_build_dir"] = "out/stale_missing_release"
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_stale_rbd = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_stale_rbd.returncode, 0, r_stale_rbd.stdout + r_stale_rbd.stderr)
        self.assertIn("release_build_dir", r_stale_rbd.stdout + r_stale_rbd.stderr)
        cfg["release_build_dir"] = "out/debug"
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_dbg_rbd = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_dbg_rbd.returncode, 0, r_dbg_rbd.stdout + r_dbg_rbd.stderr)
        self.assertIn("release_build_dir", r_dbg_rbd.stdout + r_dbg_rbd.stderr)
        # If the selected Release tree ceases to offer Release during cmake refresh, MUST fail closed (no fallback to source).
        cfg["release_build_dir"] = "out/release"
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        orig_root_cm = (c / "CMakeLists.txt").read_text(encoding="utf-8")
        (c / "CMakeLists.txt").write_text(
            'set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "" FORCE)\n' + orig_root_cm,
            encoding="utf-8",
        )
        _sync_hashes()
        r_no_rel_after = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_no_rel_after.returncode, 0, r_no_rel_after.stdout + r_no_rel_after.stderr)
        self.assertIn("no Release configuration", r_no_rel_after.stdout + r_no_rel_after.stderr)
        (c / "CMakeLists.txt").write_text(orig_root_cm, encoding="utf-8")
        _sync_hashes()
        self._configure_cmake_tree(c, bdir, build_type="Release", extra_args=["-DBUILD_HELPER=OFF", "-DUSE_ALT=ON", "-DTEST_HOOK_SHARED=ON", "-DRENAME_HOOK=OFF"])
        shutil.rmtree(old_rel)
        shutil.rmtree(rwdi_dir)
        cfg["build_dirs"] = ["out/debug", "out/release"]
        cfg.pop("release_build_dir", None)
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")

        # #13: junction and hard-link at .cmake/api/v1/query/client-resolute/codemodel-v2 refused without truncation!
        outside_q = self.tmp / "outside-query-sentinel"
        outside_q.mkdir(parents=True, exist_ok=True)
        outside_marker = outside_q / "codemodel-v2"
        outside_marker.write_text("KEEP-OUTSIDE-MARKER\n", encoding="utf-8")
        q_parent = bdir / ".cmake" / "api" / "v1" / "query"
        q_client = q_parent / "client-resolute"
        if q_client.exists():
            shutil.rmtree(q_client)
        q_parent.mkdir(parents=True, exist_ok=True)
        creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
        mkq = subprocess.run(
            ["cmd", "/c", "mklink", "/J", str(q_client), str(outside_q)],
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(mkq.returncode, 0, mkq.stdout + mkq.stderr)
        try:
            r13 = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
            self.assertNotEqual(r13.returncode, 0, r13.stdout + r13.stderr)
            self.assertIn("symlink or junction", r13.stdout + r13.stderr)
            self.assertEqual(outside_marker.read_text(encoding="utf-8"), "KEEP-OUTSIDE-MARKER\n")
        finally:
            if q_client.exists():
                os.rmdir(q_client)
        q_client.mkdir(parents=True, exist_ok=True)
        q_hl = q_client / "codemodel-v2"
        os.link(str(outside_marker), str(q_hl))
        try:
            r13_hl = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
            self.assertNotEqual(r13_hl.returncode, 0, r13_hl.stdout + r13_hl.stderr)
            self.assertIn("hard link", r13_hl.stdout + r13_hl.stderr)
            self.assertEqual(outside_marker.read_text(encoding="utf-8"), "KEEP-OUTSIDE-MARKER\n")
        finally:
            if q_hl.exists():
                q_hl.unlink()

        # #14: concurrent FileExistsError during exclusive query marker creation validates winner's marker cleanly!
        orig_os_open = _CONF_MOD._os.open
        race_fired = {"count": 0}

        def _racy_open(path_str, flags, *a, **kw):
            if str(path_str).endswith("codemodel-v2") and (flags & os.O_EXCL):
                race_fired["count"] += 1
                Path(path_str).write_bytes(b"")
                raise FileExistsError(path_str)
            return orig_os_open(path_str, flags, *a, **kw)

        _CONF_MOD._os.open = _racy_open
        try:
            res_race = _CONF_MOD._query_cmake_codemodel(c, cfg["tools"], build_dirs=cfg["build_dirs"])
            self.assertIsNotNone(res_race)
            self.assertGreaterEqual(race_fired["count"], 1)
        finally:
            _CONF_MOD._os.open = orig_os_open

        # #7: missing referenced target JSON in codemodel reply fails closed!
        reply_dir = bdir / ".cmake" / "api" / "v1" / "reply"
        for tf in reply_dir.glob("target-widget_hook-*.json"):
            tf.unlink()
        orig_sub_run = _CONF_MOD.subprocess.run

        def _noop_cmake_run(*a, **kw):
            return subprocess.CompletedProcess(a[0], 0, "", "")

        _CONF_MOD.subprocess.run = _noop_cmake_run
        try:
            with self.assertRaises(_CONF_MOD.Refusal) as ctx_r7:
                _CONF_MOD._query_cmake_codemodel(c, cfg["tools"], build_dirs=cfg["build_dirs"])
            self.assertIn("target reply missing", str(ctx_r7.exception))
        finally:
            _CONF_MOD.subprocess.run = orig_sub_run

        # Class regression (#16, #17, #18, #19):
        # 1. Secondary explicit cmake_lists entry point outside root codemodel (#19) is reconciled by ephemeral CMake File API.
        (c / "extra_entry").mkdir(parents=True, exist_ok=True)
        (c / "extra_entry" / "sec.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
        (c / "extra_entry" / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\n"
            "project(Secondary LANGUAGES CXX)\n"
            "add_executable(SecondaryTool WIN32 sec.cpp)\n",
            encoding="utf-8",
        )
        cfg["cmake_lists"] = ["CMakeLists.txt", "extra_entry/CMakeLists.txt"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_sec = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_sec.returncode, 0, r_sec.stdout + r_sec.stderr)
        self.assertIn("SecondaryTool", r_sec.stdout + r_sec.stderr)
        cfg["cmake_lists"] = ["CMakeLists.txt"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")

        # 2. Staged distribution with NO configured Release CMake build tree (#16, #17, #18):
        #    (a) list(APPEND CMAKE_MODULE_PATH ...) + include(Tools) WITH decoy root Tools.cmake -> discovers ModuleHelper,
        #    (b) direct include(cmake/Direct.cmake) -> discovers DirectHelper,
        #    (c) include(MissingExt OPTIONAL) with unreferenced examples/MissingExt.cmake -> does NOT invent ExampleTool,
        #    (d) removing ModuleHelper/DirectHelper leaves a correct staged distribution that PASSES (exit 0) without a Release tree!
        shutil.rmtree(c / "out")
        (c / "dist" / "widget_hook.dll").unlink(missing_ok=True)
        cfg["test_artifacts"] = []
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        (c / "cmake").mkdir(parents=True, exist_ok=True)
        (c / "Tools.cmake").write_text("# decoy root-level Tools.cmake\n", encoding="utf-8")
        (c / "cmake" / "Tools.cmake").write_text(
            "add_executable(ModuleHelper WIN32 src/main.cpp)\n",
            encoding="utf-8",
        )
        (c / "cmake" / "Direct.cmake").write_text(
            "add_executable(DirectHelper WIN32 src/main.cpp)\n",
            encoding="utf-8",
        )
        (c / "examples").mkdir(parents=True, exist_ok=True)
        (c / "examples" / "MissingExt.cmake").write_text(
            "add_executable(ExampleTool WIN32 src/main.cpp)\n",
            encoding="utf-8",
        )
        (c / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\n"
            "project(WidgetTool LANGUAGES CXX)\n"
            "add_executable(WidgetTool WIN32 src/main.cpp)\n"
            'list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")\n'
            "include(Tools)\n"
            "include(cmake/Direct.cmake)\n"
            "include(MissingExt OPTIONAL)\n"
            "add_subdirectory(src/builders)\n"
            "add_subdirectory(tests)\n",
            encoding="utf-8",
        )
        _sync_hashes()
        r_mod = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_mod.returncode, 0, r_mod.stdout + r_mod.stderr)
        self.assertIn("ModuleHelper", r_mod.stdout + r_mod.stderr)
        self.assertIn("DirectHelper", r_mod.stdout + r_mod.stderr)
        self.assertIn("BuildHelper", r_mod.stdout + r_mod.stderr)
        self.assertNotIn("ExampleTool", r_mod.stdout + r_mod.stderr)

        # Correct staged distribution with absent optional include and unreferenced examples/MissingExt.cmake
        # PASSES without a Release tree (tests/RENAME_HOOK=OFF adds no production executables).
        (c / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\n"
            "project(WidgetTool LANGUAGES CXX)\n"
            "add_executable(WidgetTool WIN32 src/main.cpp)\n"
            "include(MissingExt OPTIONAL)\n"
            "add_subdirectory(tests)\n",
            encoding="utf-8",
        )
        _sync_hashes()
        r_opt = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertEqual(r_opt.returncode, 0, r_opt.stdout + r_opt.stderr)

        # #20 + #21 + #22 + #23:
        # CMakeLists.txt with STRING cache variable EDITION, BOOL option BUILD_HELPER, and an unrelated
        # optional component BROKEN_OPT whose ON branch fails configure (missing dependency):
        (c / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\n"
            "project(WidgetTool LANGUAGES CXX)\n"
            "add_executable(WidgetTool WIN32 src/main.cpp)\n"
            'set(EDITION "community" CACHE STRING "package edition")\n'
            'if(EDITION STREQUAL "pro")\n'
            "  add_executable(ProTool WIN32 src/main.cpp)\n"
            "endif()\n"
            "option(BUILD_HELPER \"enable builder helper\" OFF)\n"
            "if(BUILD_HELPER)\n"
            "  add_subdirectory(src/builders)\n"
            "endif()\n"
            "option(BROKEN_OPT \"unrelated optional dep\" OFF)\n"
            "if(BROKEN_OPT)\n"
            '  message(FATAL_ERROR "missing optional dependency")\n'
            "endif()\n"
            "get_property(_is_mc GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)\n"
            "if(_is_mc)\n"
            "  add_executable(MultiConfigTool WIN32 src/main.cpp)\n"
            "endif()\n"
            'if(cmake_build_type STREQUAL "pro")\n'
            "  add_executable(LowerVarTool WIN32 src/main.cpp)\n"
            "endif()\n"
            "include(MissingExt OPTIONAL)\n"
            "add_subdirectory(tests)\n",
            encoding="utf-8",
        )
        # #21 + #22 + #23: build preset inheriting configurePreset from an included preset file (ahead of local parent):
        # - presets/pro-base.json defines base-pro -> release-pro (EDITION=pro);
        # - package-std inherits base-std -> release-std (BUILD_HELPER=OFF, EDITION=community) -> PASSES (exit 0) (#22, #23);
        # - package-pro inherits ["base-pro", "base-std"] -> first parent from include wins -> discovers ProTool (#21);
        # - package-bad-parent inherits ["missing-parent", "base-std"] -> MUST fail closed, never fall through to base-std (#21)!
        (c / "presets").mkdir(parents=True, exist_ok=True)
        (c / "presets" / "pro-base.json").write_text(
            json.dumps({
                "version": 4,
                "configurePresets": [
                    {"name": "release-pro", "generator": "Ninja", "cacheVariables": {"CMAKE_BUILD_TYPE": "Release", "BUILD_HELPER": "OFF", "EDITION": "pro"}},
                ],
                "buildPresets": [
                    {"name": "base-pro", "configurePreset": "release-pro"},
                ],
            }),
            encoding="utf-8",
        )
        (c / "CMakePresets.json").write_text(
            json.dumps({
                "version": 4,
                "include": ["presets/pro-base.json"],
                "configurePresets": [
                    {"name": "release-std", "generator": "Ninja", "cacheVariables": {"CMAKE_BUILD_TYPE": "Release", "BUILD_HELPER": "OFF", "EDITION": "community"}},
                ],
                "buildPresets": [
                    {"name": "base-std", "configurePreset": "release-std"},
                    {"name": "package-std", "inherits": "base-std"},
                    {"name": "package-pro", "inherits": ["base-pro", "base-std"]},
                ],
            }),
            encoding="utf-8",
        )
        cfg["build_command"] = ["cmake", "--build", "--preset", "package-std"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_pstd = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertEqual(r_pstd.returncode, 0, r_pstd.stdout + r_pstd.stderr)

        cfg["build_command"] = ["cmake", "--build", "--preset", "package-pro"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_ppro = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_ppro.returncode, 0, r_ppro.stdout + r_ppro.stderr)
        self.assertIn("ProTool", r_ppro.stdout + r_ppro.stderr)

        # Missing parent in inherits (first OR second) and non-object included preset JSON MUST fail closed without crashing (#21, #25, #26).
        (c / "CMakePresets.json").write_text(
            json.dumps({
                "version": 4,
                "configurePresets": [
                    {"name": "release-std", "cacheVariables": {"CMAKE_BUILD_TYPE": "Release", "BUILD_HELPER": "OFF", "EDITION": "community"}},
                ],
                "buildPresets": [
                    {"name": "base-std", "configurePreset": "release-std"},
                    {"name": "package-bad-parent", "inherits": ["missing-parent", "base-std"]},
                    {"name": "package-bad-second-parent", "inherits": ["base-std", "missing-parent"]},
                ],
            }),
            encoding="utf-8",
        )
        cfg["build_command"] = ["cmake", "--build", "--preset", "package-bad-parent"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_pbad = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_pbad.returncode, 0, r_pbad.stdout + r_pbad.stderr)
        self.assertIn("package-bad-parent", r_pbad.stdout + r_pbad.stderr)

        cfg["build_command"] = ["cmake", "--build", "--preset", "package-bad-second-parent"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_pbad2 = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_pbad2.returncode, 0, r_pbad2.stdout + r_pbad2.stderr)
        self.assertIn("package-bad-second-parent", r_pbad2.stdout + r_pbad2.stderr)

        (c / "presets" / "bad-list.json").write_text("[]", encoding="utf-8")
        (c / "CMakePresets.json").write_text(
            json.dumps({
                "version": 4,
                "include": ["presets/bad-list.json"],
                "buildPresets": [{"name": "package-list", "configurePreset": "release-std"}],
            }),
            encoding="utf-8",
        )
        cfg["build_command"] = ["cmake", "--build", "--preset", "package-list"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_plist = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_plist.returncode, 0, r_plist.stdout + r_plist.stderr)
        self.assertIn("package-list", r_plist.stdout + r_plist.stderr)
        self.assertNotIn("Traceback", r_plist.stdout + r_plist.stderr)

        # #27: UTF-16 encoded included preset file MUST return a named refusal (never a UnicodeDecodeError traceback).
        (c / "presets" / "bad-utf16.json").write_bytes('{"version": 4}'.encode("utf-16"))
        (c / "CMakePresets.json").write_text(
            json.dumps({
                "version": 4,
                "include": ["presets/bad-utf16.json"],
                "buildPresets": [{"name": "package-utf16", "configurePreset": "release-std"}],
            }),
            encoding="utf-8",
        )
        cfg["build_command"] = ["cmake", "--build", "--preset", "package-utf16"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_putf16 = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_putf16.returncode, 0, r_putf16.stdout + r_putf16.stderr)
        self.assertIn("package-utf16", r_putf16.stdout + r_putf16.stderr)
        self.assertNotIn("Traceback", r_putf16.stdout + r_putf16.stderr)

        cfg["build_command"] = ["cmake", "--build", "--preset", "package-missing"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_pmiss = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_pmiss.returncode, 0, r_pmiss.stdout + r_pmiss.stderr)
        self.assertIn("package-missing", r_pmiss.stdout + r_pmiss.stderr)
        (c / "CMakePresets.json").unlink()
        shutil.rmtree(c / "presets")

        # #28: CMake initial-cache file (-C release-options.cmake) in build_command MUST be forwarded
        # to the ephemeral configure so optional executables enabled by the cache script are not omitted.
        (c / "release-options.cmake").write_text('set(EDITION "pro" CACHE STRING "" FORCE)\n', encoding="utf-8")
        cfg["build_command"] = ["cmake", "-S", ".", "-B", "build/release", "-C", "release-options.cmake"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_cache = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_cache.returncode, 0, r_cache.stdout + r_cache.stderr)
        self.assertIn("ProTool", r_cache.stdout + r_cache.stderr)

        # #31: Public CLI --cmake-arg=-Crelease-options.cmake MUST also be accepted and forwarded!
        cfg.pop("build_command", None)
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_cli_cache = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p), "--cmake-arg=-Crelease-options.cmake"],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_cli_cache.returncode, 0, r_cli_cache.stdout + r_cli_cache.stderr)
        self.assertIn("ProTool", r_cli_cache.stdout + r_cli_cache.stderr)

        # #30: Generator flag (-G "Ninja Multi-Config") MUST be forwarded rather than overwritten by -G Ninja.
        cfg["build_command"] = ["cmake", "-S", ".", "-B", "build/release", "-G", "Ninja Multi-Config"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_mc = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_mc.returncode, 0, r_mc.stdout + r_mc.stderr)
        self.assertIn("MultiConfigTool", r_mc.stdout + r_mc.stderr)

        # Strict allowlist class regression: any unrecognized CMake configure flag MUST fail closed by name.
        cfg["build_command"] = ["cmake", "-S", ".", "--unknown-future-flag"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_unk = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_unk.returncode, 0, r_unk.stdout + r_unk.stderr)
        self.assertIn("--unknown-future-flag", r_unk.stdout + r_unk.stderr)

        # #32: Case-sensitive CMake variable (-Dcmake_build_type=pro) MUST NOT be discarded by uppercasing!
        cfg["build_command"] = ["cmake", "-S", ".", "-B", "build/release", "-Dcmake_build_type=pro"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_lower = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_lower.returncode, 0, r_lower.stdout + r_lower.stderr)
        self.assertIn("LowerVarTool", r_lower.stdout + r_lower.stderr)

        # #20: Wrapper scripts named cmake.cmd / tools/cmake.cmd, repo-local tools/cmake.exe, and
        # PATH cmake.cmd shims MUST be refused as opaque build commands!
        cfg["build_command"] = ["tools/cmake.cmd", "-S", ".", "-DBUILD_HELPER=OFF"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_cmd_wrap = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_cmd_wrap.returncode, 0, r_cmd_wrap.stdout + r_cmd_wrap.stderr)
        self.assertIn("opaque build script", r_cmd_wrap.stdout + r_cmd_wrap.stderr)

        cfg["build_command"] = ["tools/cmake.exe", "-S", ".", "-DBUILD_HELPER=OFF"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_exe_wrap = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_exe_wrap.returncode, 0, r_exe_wrap.stdout + r_exe_wrap.stderr)
        self.assertIn("opaque build script", r_exe_wrap.stdout + r_exe_wrap.stderr)

        shim_dir = self.tmp / "cmake-shim-path"
        shim_dir.mkdir(exist_ok=True)
        (shim_dir / "cmake.cmd").write_text("@echo off\r\nexit /b 0\r\n", encoding="utf-8")
        shim_env = dict(os.environ)
        shim_env["PATH"] = str(shim_dir) + os.pathsep + shim_env.get("PATH", "")
        cfg["build_command"] = ["cmake", "-S", ".", "-DBUILD_HELPER=OFF"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_path_shim = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)],
            cwd=str(self.third_cwd),
            env=shim_env,
            capture_output=True,
            text=True,
            creationflags=subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0,
        )
        self.assertNotEqual(r_path_shim.returncode, 0, r_path_shim.stdout + r_path_shim.stderr)
        self.assertIn("non-binary wrapper", r_path_shim.stdout + r_path_shim.stderr)

        # #33: build_command -S <subdir> (and joined -S<subdir>) MUST evaluate that source directory
        # instead of silently discarding -S and evaluating only the root CMakeLists.txt; escaping -S fails closed.
        pkg_dir = c / "packaging"
        pkg_dir.mkdir(exist_ok=True)
        (pkg_dir / "pkg.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
        (pkg_dir / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\nproject(PkgProj LANGUAGES CXX)\n"
            "if(CMAKE_CXX_COMPILER MATCHES \"clang\\\\+\\\\+\")\n  add_executable(CustomCompilerTool pkg.cpp)\nendif()\n"
            "if(CMAKE_GENERATOR STREQUAL \"MinGW Makefiles\" AND CMAKE_MAKE_PROGRAM MATCHES \"ninja\")\n"
            "  message(FATAL_ERROR \"ninja injected into MinGW Makefiles\")\nendif()\n"
            "add_executable(PackagingTool pkg.cpp)\n",
            encoding="utf-8",
        )
        saved_cm_lists = cfg.pop("cmake_lists", None)
        for s_args in (["-S", "packaging"], ["-Spackaging"]):
            cfg["build_command"] = ["cmake", *s_args, "-B", "build/release"]
            (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
            _sync_hashes()
            r_pkg = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
            self.assertNotEqual(r_pkg.returncode, 0, r_pkg.stdout + r_pkg.stderr)
            self.assertIn("PackagingTool", r_pkg.stdout + r_pkg.stderr)
        # #20: Consumer-supplied -DCMAKE_CXX_COMPILER must reach CMake and discover compiler-gated CustomCompilerTool.
        sdk_cxx = (SDK_ROOT / "reskit" / "llvm-mingw" / "bin" / "clang++.exe").as_posix()
        cfg["build_command"] = ["cmake", "-S", "packaging", "-B", "build/release", f"-DCMAKE_CXX_COMPILER={sdk_cxx}"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_cc = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_cc.returncode, 0, r_cc.stdout + r_cc.stderr)
        self.assertIn("CustomCompilerTool", r_cc.stdout + r_cc.stderr)
        # #35: Non-Ninja generator (-G "MinGW Makefiles") must NOT receive -DCMAKE_MAKE_PROGRAM=<ninja>.
        cfg["build_command"] = ["cmake", "-S", "packaging", "-B", "build/release", "-G", "MinGW Makefiles"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_mm = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotIn("ninja injected into MinGW Makefiles", r_mm.stdout + r_mm.stderr)
        cfg["build_command"] = ["cmake", "-S", "../outside", "-B", "build/release"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_pkg_esc = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_pkg_esc.returncode, 0, r_pkg_esc.stdout + r_pkg_esc.stderr)
        self.assertIn("escapes consumer root", r_pkg_esc.stdout + r_pkg_esc.stderr)
        if saved_cm_lists is not None:
            cfg["cmake_lists"] = saved_cm_lists
        shutil.rmtree(pkg_dir, ignore_errors=True)

        # Non-configure CMake mode (--workflow) MUST fail closed instead of silently dropping options.
        cfg["build_command"] = ["cmake", "--workflow", "--preset", "release"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_wf = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_wf.returncode, 0, r_wf.stdout + r_wf.stderr)
        self.assertIn("--workflow", r_wf.stdout + r_wf.stderr)
        (c / "release-options.cmake").unlink()

        # #20 + #24: Opaque build script (e.g. pwsh scripts/build.ps1) with NO Release build tree MUST fail closed
        # unconditionally — even when --cmake-arg is passed (#20) AND even when cmake_lists points below root (#24)!
        cfg["build_command"] = ["pwsh", "scripts/build.ps1"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        _sync_hashes()
        r_opaque = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_opaque.returncode, 0, r_opaque.stdout + r_opaque.stderr)
        self.assertIn("opaque build script", r_opaque.stdout + r_opaque.stderr)

        r_opaque_cli = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p), "--cmake-arg=-DBUILD_HELPER=OFF"],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_opaque_cli.returncode, 0, r_opaque_cli.stdout + r_opaque_cli.stderr)
        self.assertIn("opaque build script", r_opaque_cli.stdout + r_opaque_cli.stderr)

        cfg["cmake_lists"] = ["extra_entry/CMakeLists.txt"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_opaque_sub = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_opaque_sub.returncode, 0, r_opaque_sub.stdout + r_opaque_sub.stderr)
        self.assertIn("opaque build script", r_opaque_sub.stdout + r_opaque_sub.stderr)
        cfg["cmake_lists"] = ["CMakeLists.txt"]

        # Direct cmake configure build_command or --cmake-arg (without opaque build_command) works cleanly:
        cfg["build_command"] = ["cmake", "-S", ".", "-B", "out/release", "-DBUILD_HELPER=ON"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_bc = _run_py(CONFORMANCE_SCRIPT, ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p)], cwd=self.third_cwd)
        self.assertNotEqual(r_bc.returncode, 0, r_bc.stdout + r_bc.stderr)
        self.assertIn("BuildHelper", r_bc.stdout + r_bc.stderr)
        cfg.pop("build_command", None)
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r_cli_arg = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p), "--cmake-arg=-DEDITION=pro"],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r_cli_arg.returncode, 0, r_cli_arg.stdout + r_cli_arg.stderr)
        self.assertIn("ProTool", r_cli_arg.stdout + r_cli_arg.stderr)

        # 3. #5 + #8: test_artifacts with NO configured Release tree (or an unnamed single-config tree) MUST still fail closed!
        (c / "dist" / "renamed_hook.dll").write_bytes(b"STALE-RENAMED")
        cfg["test_artifacts"] = ["dist/renamed_hook.dll"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r89 = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p), "--cmake-arg=-DBUILD_HELPER=OFF"],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r89.returncode, 0, r89.stdout + r89.stderr)
        self.assertIn("renamed_hook.dll", r89.stdout + r89.stderr)
        self.assertIn("configured Release CMake build tree", r89.stdout + r89.stderr)

        unnamed_bdir = c / "out" / "unnamed"
        unnamed_bdir.mkdir(parents=True, exist_ok=True)
        (unnamed_bdir / "CMakeCache.txt").write_text(
            f"CMAKE_HOME_DIRECTORY:INTERNAL={c.resolve().as_posix()}\nCMAKE_BUILD_TYPE:STRING=\n",
            encoding="utf-8",
        )
        cfg["build_dirs"] = ["out/unnamed"]
        (c / "conformance.json").write_text(json.dumps(cfg), encoding="utf-8")
        r8_unnamed = _run_py(
            CONFORMANCE_SCRIPT,
            ["--root", str(c), "--tidy-log", str(log_p), "--tidy-result", str(res_p), "--cmake-arg=-DBUILD_HELPER=OFF"],
            cwd=self.third_cwd,
        )
        self.assertNotEqual(r8_unnamed.returncode, 0, r8_unnamed.stdout + r8_unnamed.stderr)
        self.assertIn("renamed_hook.dll", r8_unnamed.stdout + r8_unnamed.stderr)
        self.assertIn("configured Release CMake build tree", r8_unnamed.stdout + r8_unnamed.stderr)

    def test_elevated_smoke_readback_public_cli_absent(self) -> None:
        # Chain 3 plan review #5: public CLI -Readback exits 2 and names the absent consumer-scoped task.
        creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
        c = self.tmp / "readback-absent-consumer"
        _make_consumer_fixture(c)
        r = subprocess.run(
            ["pwsh", "-NoProfile", "-File", str(SDK_ROOT / "tools" / "elevated-smoke.ps1"), "-ConsumerRoot", str(c), "-Readback"],
            cwd=self.third_cwd,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn("no ElevatedSmoke-", r.stdout + r.stderr)

    def test_no_legacy_tool_references_in_sdk_scripts(self) -> None:
        creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
        needle = "Reg" + "Studio"
        r = subprocess.run(
            ["git", "grep", "-n", needle, "scripts"],
            cwd=SDK_ROOT,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(r.stdout.strip(), "", f"unexpected legacy tool hits in scripts/:\n{r.stdout}")


if __name__ == "__main__":
    unittest.main()
