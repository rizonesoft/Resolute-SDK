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


def _run_py(script: Path, args: list[str], cwd: Path, env: dict[str, str] | None = None):
    creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    return subprocess.run(
        [sys.executable, str(script), *args],
        cwd=cwd,
        capture_output=True,
        text=True,
        env=env,
        timeout=60,
        creationflags=creationflags,
    )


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
) -> tuple[Path, Path]:
    """Create a complete, valid standalone consumer repo and bound tidy evidence."""
    (root / "src").mkdir(parents=True, exist_ok=True)
    (root / "src" / "main.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
    (root / "CMakeLists.txt").write_text(
        f"cmake_minimum_required(VERSION 3.25)\n"
        f"project({tool_name})\n"
        f"add_executable({tool_name} WIN32 src/main.cpp)\n",
        encoding="utf-8",
    )
    (root / "todo").mkdir(parents=True, exist_ok=True)
    (root / "todo" / ".tidy-baseline").write_text(
        f"count: 0\ntarget {tool_name}: 0\n", encoding="utf-8"
    )
    exe_path = root / exe_rel
    exe_path.parent.mkdir(parents=True, exist_ok=True)
    exe_path.write_bytes(_CONF_MOD.make_pe(["KERNEL32.dll"]))
    debug_exe_path = root / debug_exe_rel
    debug_exe_path.parent.mkdir(parents=True, exist_ok=True)
    debug_exe_path.write_bytes(_CONF_MOD.make_pe(["KERNEL32.dll"]))

    (root / "build" / "release").mkdir(parents=True, exist_ok=True)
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
        ]
        for needle, payload in cases:
            d = self.tmp / f"case-{abs(hash(needle))}"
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
                start_timeout=10.0,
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

    def test_no_regstudio_references_in_sdk_scripts(self) -> None:
        creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
        r = subprocess.run(
            ["git", "grep", "-n", "RegStudio", "scripts"],
            cwd=SDK_ROOT,
            capture_output=True,
            text=True,
            creationflags=creationflags,
        )
        self.assertEqual(r.stdout.strip(), "", f"unexpected RegStudio hits in scripts/:\n{r.stdout}")


if __name__ == "__main__":
    unittest.main()
