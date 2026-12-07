"""Unit tests for scripts/check-all.ps1, scripts/ci-gate-summary.ps1, and gates.yml (D00 T01 s4)."""

from __future__ import annotations

import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CHECK_ALL = ROOT / "scripts" / "check-all.ps1"
SUMMARY = ROOT / "scripts" / "ci-gate-summary.ps1"
WORKFLOW = ROOT / ".github" / "workflows" / "gates.yml"

EXPECTED_GATES = [
    "build Debug",
    "build Release",
    "tidy ratchet",
    "ratchet self-test",
    "tests debug",
    "tests release",
    "graph validate",
    "plan --check",
    "design lint",
    "brand assets",
    "reviewers pin",
    "agent tiers",
    "profile self-test",
    "conformance self-test",
    "refdata verify self-test",
    "refdata embed self-test",
    "refdata server self-test",
    "smoke self-test",
    "elevated-smoke self-test",
    "scripts unit tests",
    "hardening",
    "asan",
    "toolchain",
]

BLOCKING_GATES = EXPECTED_GATES[:-1]
SKIP_BUILD_GATES = {
    "build Debug",
    "build Release",
    "tidy ratchet",
    "tests debug",
    "tests release",
    "hardening",
    "asan",
}


def kill_process_tree(pid: int) -> None:
    if os.name == "nt":
        subprocess.run(
            ["taskkill", "/F", "/T", "/PID", str(pid)],
            capture_output=True,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
    else:
        import signal
        try:
            os.killpg(pid, signal.SIGKILL)
        except ProcessLookupError:
            pass


def run_pwsh(
    args: list[str],
    cwd: Path = ROOT,
    env: dict[str, str] | None = None,
    timeout: int = 120,
) -> subprocess.CompletedProcess[str]:
    full_env = dict(os.environ)
    if env:
        full_env.update(env)
    creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    proc = subprocess.Popen(
        ["pwsh", "-NoProfile", *args],
        cwd=cwd,
        env=full_env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
        creationflags=creationflags,
    )
    try:
        stdout, stderr = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        kill_process_tree(proc.pid)
        proc.wait(timeout=15)
        raise
    return subprocess.CompletedProcess(proc.args, proc.returncode, stdout, stderr)


def extract_catch2_failure_block(log_text: str, case_name: str) -> str | None:
    """Return the single Catch2 failure report block for `case_name`, or None if absent."""
    marker = f"Filters: \"{case_name}\""
    start = log_text.find(marker)
    if start == -1:
        return None
    end = log_text.find("===============================================================================", start)
    if end == -1:
        return log_text[start:]
    return log_text[start:end]


def assert_golden_pixel_mismatch_in_case_block(log_text: str, case_name: str, golden_stem: str) -> None:
    """Verify a single Catch2 assertion report inside `case_name` failed pixel comparison for `golden_stem`."""
    block = extract_catch2_failure_block(log_text, case_name)
    if block is None:
        raise AssertionError(f"missing Catch2 failure block for {case_name!r}")
    # Split into per-assertion reports (each starts with `<file>:<line>: FAILED:`).
    assertions = re.split(r"(?m)(?=^\S.*?:\d+:\s+FAILED:)", block)
    matched = False
    for report in assertions:
        if ": FAILED:" not in report:
            continue
        if f'name := "{golden_stem}"' not in report:
            continue
        if "LoadPng(" in report:
            continue
        if re.search(r"differing pixels:\s*[1-9]\d*", report) and "differing == 0" in report:
            matched = True
            break
    if not matched:
        raise AssertionError(
            f"no single Catch2 assertion in {case_name!r} proved pixel mismatch (differing == 0 with differing pixels > 0) for {golden_stem!r}"
        )


def _make_junction(link: Path, target: Path) -> None:
    """Create a Windows directory junction passing both paths via environment data (no cmd.exe metacharacter parsing)."""
    proc = run_pwsh(
        ["-Command", "New-Item -ItemType Junction -Path $env:JUNC_LINK -Target $env:JUNC_TARGET | Out-Null"],
        env={"JUNC_LINK": str(link), "JUNC_TARGET": str(target)},
    )
    if proc.returncode != 0:
        raise RuntimeError(f"New-Item -ItemType Junction failed:\n{proc.stdout}\n{proc.stderr}")


class CheckAllTests(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="check-all-test-")).resolve()
        self.log_dir = self.tmp / "logs"

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def _write_overrides(self, mapping: dict[str, list[str]]) -> Path:
        p = self.tmp / "overrides.json"
        p.write_text(json.dumps(mapping, indent=2), encoding="utf-8")
        return p

    def _pass_overrides(self) -> dict[str, list[str]]:
        ok_cmd = [sys.executable, "-c", "print('ok')"]
        return {name: list(ok_cmd) for name in EXPECTED_GATES}

    def test_plan_json_verifies_exact_production_commands(self):
        proc = run_pwsh([
            "-File", str(CHECK_ALL),
            "-LogDir", str(self.log_dir),
            "-PrintPlanJson",
        ])
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        plan = json.loads(proc.stdout)
        self.assertEqual([g["Name"] for g in plan], EXPECTED_GATES)
        by_name = {g["Name"]: g for g in plan}

        self.assertEqual(by_name["build Debug"]["Exe"], "pwsh")
        self.assertIn("-Config", by_name["build Debug"]["Args"])
        self.assertIn("Debug", by_name["build Debug"]["Args"])
        self.assertIn(str(self.log_dir / "build-debug"), by_name["build Debug"]["Args"])

        self.assertEqual(by_name["build Release"]["Exe"], "pwsh")
        self.assertIn("Release", by_name["build Release"]["Args"])
        self.assertIn(str(self.log_dir / "build-release"), by_name["build Release"]["Args"])

        self.assertTrue(by_name["tests debug"]["Exe"].lower().endswith(r"reskit\cmake\bin\ctest.exe"))
        self.assertEqual(by_name["tests debug"]["Args"], ["--preset", "debug", "--output-on-failure"])
        self.assertTrue(by_name["tests debug"]["ClearUpdateGoldens"])

        self.assertTrue(by_name["tests release"]["Exe"].lower().endswith(r"reskit\cmake\bin\ctest.exe"))
        self.assertEqual(by_name["tests release"]["Args"], ["--preset", "release", "--output-on-failure"])
        self.assertTrue(by_name["tests release"]["ClearUpdateGoldens"])

        self.assertIn("validate", by_name["graph validate"]["Args"])
        self.assertIn("--check", by_name["plan --check"]["Args"])
        self.assertTrue(any("design-lint.py" in a for a in by_name["design lint"]["Args"]))
        self.assertTrue(any("profile-check.py" in a for a in by_name["profile self-test"]["Args"]))
        self.assertIn("--self-test", by_name["profile self-test"]["Args"])
        self.assertTrue(any("conformance-check.py" in a for a in by_name["conformance self-test"]["Args"]))
        self.assertIn("--self-test", by_name["conformance self-test"]["Args"])
        self.assertTrue(any("refdata-verify.py" in a for a in by_name["refdata verify self-test"]["Args"]))
        self.assertIn("--self-test", by_name["refdata verify self-test"]["Args"])
        self.assertTrue(any("refdata-embed.py" in a for a in by_name["refdata embed self-test"]["Args"]))
        self.assertIn("--self-test", by_name["refdata embed self-test"]["Args"])
        self.assertEqual(by_name["refdata server self-test"]["Exe"], "pwsh")
        self.assertTrue(any("server.ps1" in a for a in by_name["refdata server self-test"]["Args"]))
        self.assertIn("-SelfTest", by_name["refdata server self-test"]["Args"])
        self.assertTrue(any("smoke-run.py" in a for a in by_name["smoke self-test"]["Args"]))
        self.assertIn("--self-test", by_name["smoke self-test"]["Args"])
        self.assertEqual(by_name["elevated-smoke self-test"]["Exe"], "pwsh")
        self.assertTrue(any("elevated-smoke.ps1" in a for a in by_name["elevated-smoke self-test"]["Args"]))
        self.assertIn("-SelfTest", by_name["elevated-smoke self-test"]["Args"])
        self.assertTrue(any("review_pin.py" in a for a in by_name["reviewers pin"]["Args"]))
        self.assertTrue(any("verify-agent-tiers.mjs" in a for a in by_name["agent tiers"]["Args"]))
        self.assertIn("discover", by_name["scripts unit tests"]["Args"])

    def test_refuses_logdir_inside_checkout_without_creating_it(self):
        rel_inside = "tmp-forbidden-gate-logs-test"
        target = ROOT / rel_inside
        self.assertFalse(target.exists())
        proc = run_pwsh(["-File", str(CHECK_ALL), "-LogDir", f".\\{rel_inside}"])
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn("refusing -LogDir inside checkout", proc.stdout)
        self.assertFalse(target.exists(), "check-all created LogDir inside checkout before refusing")

    def test_all_pass_exact_order_and_from_subdir(self):
        ov = self._write_overrides(self._pass_overrides())
        proc = run_pwsh(
            [
                "-File", str(CHECK_ALL),
                "-LogDir", str(self.log_dir),
                "-GateOverridesJson", str(ov),
            ],
            cwd=ROOT / "scripts",
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("check-all: 23 gate(s) ok", proc.stdout)
        self.assertTrue((self.log_dir / "gate-results.json").is_file())
        seen = []
        for line in proc.stdout.splitlines():
            m = re.match(r"^\s{2}(.+?)\s+(ok|FAILED|skipped|behind|unknown)\s+[0-9.]+s", line)
            if m:
                seen.append(m.group(1).strip())
        self.assertEqual(seen, EXPECTED_GATES)

    def test_every_blocking_gate_failure_stops_with_exit_1_and_tail(self):
        for gate in BLOCKING_GATES:
            with self.subTest(gate=gate):
                mapping = self._pass_overrides()
                mapping[gate] = [
                    sys.executable,
                    "-c",
                    "import sys; [print(f'line-{i}') for i in range(1, 41)]; sys.exit(1)",
                ]
                ov = self._write_overrides(mapping)
                log_dir = self.tmp / f"fail-{re.sub(r'[^a-z0-9]+', '-', gate.lower())}"
                proc = run_pwsh([
                    "-File", str(CHECK_ALL),
                    "-LogDir", str(log_dir),
                    "-GateOverridesJson", str(ov),
                ])
                self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
                self.assertIn("check-all: 1 of 23 gate(s) FAILED", proc.stdout)
                self.assertIn(f"--- {gate}: last 25 lines of", proc.stdout)
                self.assertIn("line-40", proc.stdout)
                self.assertNotIn("line-1\n", proc.stdout)

    def test_skip_build_contract(self):
        mapping = self._pass_overrides()
        for g in SKIP_BUILD_GATES:
            mapping[g] = [sys.executable, "-c", "import sys; sys.exit(9)"]
        ov = self._write_overrides(mapping)
        proc = run_pwsh([
            "-File", str(CHECK_ALL),
            "-SkipBuild",
            "-LogDir", str(self.log_dir),
            "-GateOverridesJson", str(ov),
        ])
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("check-all: 16 gate(s) ok, 7 skipped (-SkipBuild)", proc.stdout)
        for g in SKIP_BUILD_GATES:
            self.assertRegex(proc.stdout, rf"{re.escape(g)}\s+skipped\s+0\.0s\s+-SkipBuild")

    def test_real_golden_mismatch_under_update_goldens_fails_and_preserves_golden(self):
        debug_exe = ROOT / "build" / "debug" / "tests" / "resolute_tests.exe"
        if not debug_exe.is_file():
            self.skipTest("build/debug/tests/resolute_tests.exe not built")
        # Copy tracked goldens into an isolated temp directory so tracked files are never written even if killed.
        golden_copy = self.tmp / "golden-copy"
        shutil.copytree(ROOT / "tests" / "golden", golden_copy)
        target_golden = golden_copy / "contentview-empty-dark-144.png"
        other_golden = golden_copy / "contentview-empty-light-144.png"
        mut_bytes = other_golden.read_bytes()
        target_golden.write_bytes(mut_bytes)
        mut_sha = hashlib.sha256(mut_bytes).hexdigest()

        mapping = self._pass_overrides()
        # Keep tests debug REAL so real CTest runs with RESOLUTE_UPDATE_GOLDENS stripped.
        mapping.pop("tests debug")
        ov = self._write_overrides(mapping)
        log_dir = self.tmp / "golden-guard"
        proc = run_pwsh(
            [
                "-File", str(CHECK_ALL),
                "-LogDir", str(log_dir),
                "-GateOverridesJson", str(ov),
            ],
            env={
                "RESOLUTE_UPDATE_GOLDENS": "1",
                "RESOLUTE_GOLDEN_DIR_OVERRIDE": str(golden_copy),
            },
            timeout=180,
        )
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn("tests debug", proc.stdout)
        self.assertIn("FAILED", proc.stdout)
        gate_log = (log_dir / "gate-tests-debug.log").read_text(encoding="utf-8", errors="replace")
        assert_golden_pixel_mismatch_in_case_block(
            gate_log,
            "Content view renders its states as the goldens",
            "contentview-empty-dark-144",
        )
        after_sha = hashlib.sha256(target_golden.read_bytes()).hexdigest()
        self.assertEqual(after_sha, mut_sha, "RESOLUTE_UPDATE_GOLDENS=1 overwrote the golden during check-all")

    def test_golden_block_parser_rejects_same_case_and_cross_case_decoys(self):
        # Cross-case decoy: selected golden fails LoadPng; another case prints pixel diff.
        cross_case = (
            'Filters: "Content view renders its states as the goldens"\n'
            'tests\\ui_render_test.cpp:211: FAILED:\n'
            '  REQUIRE( LoadPng(golden, want) )\n'
            'with message:\n'
            '  name := "contentview-empty-dark-144"\n'
            '===============================================================================\n'
            'Filters: "Toolbar renders full and overflowed as the goldens"\n'
            'tests\\ui_render_test.cpp:226: FAILED:\n'
            '  CHECK( differing == 0 )\n'
            'with message:\n'
            '  name := "toolbar-dark-144"\n'
            '  differing pixels: 42 (tolerance 2 per channel)\n'
            '===============================================================================\n'
        )
        with self.assertRaises(AssertionError):
            assert_golden_pixel_mismatch_in_case_block(
                cross_case,
                "Content view renders its states as the goldens",
                "contentview-empty-dark-144",
            )
        # Same-case dimension-failure decoy (no LoadPng anywhere): selected golden fails dimension check,
        # while a sibling golden in the SAME case fails pixel comparison.
        same_case_dimension = (
            'Filters: "Content view renders its states as the goldens"\n'
            'tests\\ui_render_test.cpp:215: FAILED:\n'
            '  CHECK( want.w == actual.w )\n'
            'with message:\n'
            '  name := "contentview-empty-dark-144"\n'
            '  size: actual 600x400, golden 500x400\n'
            '\n'
            'tests\\ui_render_test.cpp:226: FAILED:\n'
            '  CHECK( differing == 0 )\n'
            'with message:\n'
            '  name := "contentview-empty-light-144"\n'
            '  differing pixels: 42 (tolerance 2 per channel)\n'
            '===============================================================================\n'
        )
        with self.assertRaises(AssertionError):
            assert_golden_pixel_mismatch_in_case_block(
                same_case_dimension,
                "Content view renders its states as the goldens",
                "contentview-empty-dark-144",
            )

    def test_ci_gate_summary_surfaces_early_diagnostic_above_tail(self):
        self.log_dir.mkdir(parents=True, exist_ok=True)
        # Put a failing Catch2 case 150 lines before the end (well above the 80-line tail).
        early_block = [
            " 31/109 Test  #32: CI red proof: fails on purpose ...***Failed    0.12 sec",
            "tests\\dpi_test.cpp:71: FAILED:",
            "  REQUIRE( 1 == 2 )",
            "assertions: 1 | 1 failed",
        ]
        filler = [f" {i}/109 Test #{i}: passing case ... Passed 0.1s" for i in range(40, 190)]
        (self.log_dir / "gate-tests-debug.log").write_text("\n".join(early_block + filler) + "\n", encoding="utf-8")
        (self.log_dir / "gate-results.json").write_text(
            json.dumps([
                {
                    "Name": "tests debug",
                    "Status": "FAILED",
                    "Seconds": 10.0,
                    "LogFile": "gate-tests-debug.log",
                    "Log": str(self.log_dir / "gate-tests-debug.log"),
                    "Detail": "",
                    "Failed": True,
                }
            ]),
            encoding="utf-8",
        )
        sum_proc = run_pwsh(["-File", str(SUMMARY), "-LogDir", str(self.log_dir)])
        self.assertEqual(sum_proc.returncode, 0, sum_proc.stdout + sum_proc.stderr)
        self.assertIn("Failing diagnostics above tail", sum_proc.stdout)
        self.assertIn("CI red proof: fails on purpose", sum_proc.stdout)
        self.assertIn("REQUIRE( 1 == 2 )", sum_proc.stdout)

    def test_advisory_toolchain_exit_mappings_offline(self):
        cases = [
            (0, "print('toolchain-latest: all 4 pin(s) current')", "ok", "all pins current", 0),
            (1, "print('toolchain-latest: cmake is behind, pinned 4.4.3, latest 4.5.0')", "behind", "cmake is behind, pinned 4.4.3, latest 4.5.0", 0),
            (1, "print('ParserError: script failed to load')", "FAILED", "without confirmed advisory result", 1),
            (2, "print('toolchain-latest: cmake is behind, pinned 4.4.3, latest 4.5.0')\nprint('toolchain-latest: could not reach upstream for ninja')", "unknown", "upstream unreachable; currency not checked, not current; cmake is behind, pinned 4.4.3, latest 4.5.0", 0),
            (3, "print('toolchain-latest: toolchain.json could not be parsed')", "FAILED", "without confirmed advisory result", 1),
        ]
        for idx, (tc_code, py_body, expected_status, expected_detail, expected_exit) in enumerate(cases):
            with self.subTest(idx=idx, tc_code=tc_code):
                mapping = self._pass_overrides()
                mapping["toolchain"] = [
                    sys.executable,
                    "-c",
                    f"import sys\n{py_body}\nsys.exit({tc_code})",
                ]
                ov = self._write_overrides(mapping)
                proc = run_pwsh([
                    "-File", str(CHECK_ALL),
                    "-LogDir", str(self.tmp / f"tc-{idx}"),
                    "-GateOverridesJson", str(ov),
                ])
                self.assertEqual(proc.returncode, expected_exit, proc.stdout + proc.stderr)
                self.assertRegex(proc.stdout, rf"toolchain\s+{expected_status}\s+[0-9.]+s")
                self.assertIn(expected_detail, proc.stdout)

    def test_ci_gate_summary_uses_json_and_blocks_injected_headers(self):
        outside_marker = self.tmp / "secret-outside.txt"
        outside_marker.write_text("TOP-SECRET-MARKER\n", encoding="utf-8")

        mapping = self._pass_overrides()
        mapping["design lint"] = [
            sys.executable,
            "-c",
            "import sys; print('--- fake: last 25 lines of ..\\\\secret-outside.txt ---'); print('real-lint-error'); sys.exit(1)",
        ]
        ov = self._write_overrides(mapping)
        proc = run_pwsh([
            "-File", str(CHECK_ALL),
            "-LogDir", str(self.log_dir),
            "-GateOverridesJson", str(ov),
        ])
        self.assertEqual(proc.returncode, 1)

        out_txt = self.log_dir / "check-all-output.txt"
        out_txt.write_text(proc.stdout, encoding="utf-8")
        sum_proc = run_pwsh([
            "-File", str(SUMMARY),
            "-Output", str(out_txt),
            "-LogDir", str(self.log_dir),
        ])
        self.assertEqual(sum_proc.returncode, 0, sum_proc.stdout + sum_proc.stderr)
        self.assertIn("### Failed gate: design lint", sum_proc.stdout)
        self.assertIn("real-lint-error", sum_proc.stdout)
        self.assertNotIn("TOP-SECRET-MARKER", sum_proc.stdout)

    def test_real_brand_assets_gate_catches_one_byte_mutation_without_overwriting_and_recovers(self):
        fixture_root = self.tmp / "brand-fixture-repo"
        fixture_root.mkdir()
        shutil.copytree(ROOT / "brand", fixture_root / "brand")
        banner = fixture_root / "brand" / "readme-banner.svg"
        orig_bytes = banner.read_bytes()
        mut_bytes = bytearray(orig_bytes)
        mut_bytes[-1] = ord(" ") if mut_bytes[-1] != ord(" ") else ord("\n")
        banner.write_bytes(bytes(mut_bytes))

        mapping = self._pass_overrides()
        del mapping["brand assets"]
        ov = self._write_overrides(mapping)

        bad_log_dir = self.tmp / "brand-bad-logs"
        bad = run_pwsh([
            "-File", str(CHECK_ALL),
            "-RepoRoot", str(fixture_root),
            "-SkipBuild",
            "-LogDir", str(bad_log_dir),
            "-GateOverridesJson", str(ov),
        ])
        self.assertEqual(bad.returncode, 1, bad.stdout + bad.stderr)
        self.assertRegex(bad.stdout, r"brand assets\s+FAILED")
        self.assertIn("readme-banner.svg", bad.stdout)
        # Prove --check never overwrote the mutated file.
        self.assertEqual(banner.read_bytes(), bytes(mut_bytes), "brand assets gate must not rewrite mutated asset")

        # Restore original bytes and verify the exact same gate passes.
        banner.write_bytes(orig_bytes)
        good_log_dir = self.tmp / "brand-good-logs"
        good = run_pwsh([
            "-File", str(CHECK_ALL),
            "-RepoRoot", str(fixture_root),
            "-SkipBuild",
            "-LogDir", str(good_log_dir),
            "-GateOverridesJson", str(ov),
        ])
        self.assertEqual(good.returncode, 0, good.stdout + good.stderr)
        self.assertIn("check-all: 16 gate(s) ok, 7 skipped (-SkipBuild)", good.stdout)
        self.assertRegex(good.stdout, r"brand assets\s+ok")

    def test_brand_check_fails_when_expected_asset_omitted_or_unexpected(self):
        # Exercise the real brand/build.py __main__ entry point on an isolated fixture copy so a
        # dropped expected= keyword in build.py cannot slip past this test.
        fixture = self.tmp / "brand-manifest-fixture"
        shutil.copytree(ROOT / "brand", fixture)
        build_py = fixture / "build.py"
        orig_src = build_py.read_text(encoding="utf-8")
        creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0

        # 1. Drop readme-banner.png from build() while keeping build.py's real __main__ call intact.
        omitted_src = orig_src.replace(
            'files["readme-banner.png"] = render(sources["readme-banner.svg"], 2560)',
            '# omitted readme-banner.png',
        )
        self.assertNotEqual(omitted_src, orig_src)
        build_py.write_text(omitted_src, encoding="utf-8")
        r_omit = subprocess.run(
            [sys.executable, str(build_py), "--check"],
            cwd=fixture.parent,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=60,
            creationflags=creationflags,
        )
        self.assertEqual(r_omit.returncode, 1, r_omit.stdout + r_omit.stderr)
        self.assertIn("required asset missing from generator output: readme-banner.png", r_omit.stdout)

        # 2. Add an unexpected asset WITH matching bytes on disk so byte-checking alone would pass
        # and only manifest validation rejects it.
        (fixture / "unexpected-extra.png").write_bytes(b"matching-extra-bytes")
        extra_src = orig_src.replace(
            "    return files",
            '    files["unexpected-extra.png"] = b"matching-extra-bytes"\n    return files',
        )
        self.assertNotEqual(extra_src, orig_src)
        build_py.write_text(extra_src, encoding="utf-8")
        r_extra = subprocess.run(
            [sys.executable, str(build_py), "--check"],
            cwd=fixture.parent,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=60,
            creationflags=creationflags,
        )
        self.assertEqual(r_extra.returncode, 1, r_extra.stdout + r_extra.stderr)
        self.assertIn("unexpected asset in generator output: unexpected-extra.png", r_extra.stdout)

    def test_brand_check_actionable_diagnostics_for_stdlib_python_and_missing_packages(self):
        expected_req = str((ROOT / "brand" / "requirements.txt").resolve())
        creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0

        # 1. Library callers importing brandkit without dependencies must receive ImportError, not SystemExit.
        utf8_env = dict(os.environ)
        utf8_env["PYTHONIOENCODING"] = "utf-8"
        r_lib = subprocess.run(
            [
                sys.executable,
                "-B",
                "-S",
                "-c",
                "import sys; sys.path.insert(0, 'brand')\n"
                "try:\n"
                "    import brandkit\n"
                "except ImportError as exc:\n"
                "    print('CAUGHT_IMPORT_ERROR')\n"
                "    print(getattr(exc, 'requirements_path', ''))\n"
                "    sys.exit(0)\n"
                "sys.exit(2)\n",
            ],
            cwd=ROOT,
            env=utf8_env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=30,
            creationflags=creationflags,
        )
        self.assertEqual(r_lib.returncode, 0, r_lib.stdout + r_lib.stderr)
        lines = [line.strip() for line in r_lib.stdout.splitlines() if line.strip()]
        self.assertEqual(lines, ["CAUGHT_IMPORT_ERROR", expected_req])

        # 2. Running brand/build.py --check from a path containing spaces, literal $, ASCII apostrophe,
        # and all four Unicode PowerShell single-quote delimiters (U+2018..U+201B) via a junction-backed
        # interpreter path (whose lexical abspath differs from its resolved target) prints a single-quoted
        # PowerShell command preserving BOTH the lexical interpreter path and the exact requirements path.
        tricky_fixture = self.tmp / "sdk $sdk's \u2018\u2019\u201a\u201b space" / "brand"
        shutil.copytree(ROOT / "brand", tricky_fixture)
        tricky_req = str((tricky_fixture / "requirements.txt").resolve())
        py_junc = self.tmp / "py-venv-link"
        cur_exe = Path(os.path.abspath(sys.executable))
        _make_junction(py_junc, cur_exe.parent)
        junc_exe = py_junc / cur_exe.name
        try:
            self.assertNotEqual(os.path.abspath(str(junc_exe)).lower(), str(junc_exe.resolve()).lower())
            r_sub = subprocess.run(
                [str(junc_exe), "-B", "-S", str(tricky_fixture / "build.py"), "--check"],
                cwd=ROOT / "scripts",
                env=utf8_env,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=30,
                creationflags=creationflags,
            )
            self.assertEqual(r_sub.returncode, 1, r_sub.stdout + r_sub.stderr)
            fix_match = re.search(r"(?m)^\s*fix\s*:\s*(.+)$", r_sub.stderr)
            self.assertIsNotNone(fix_match, f"missing fix line in stderr:\n{r_sub.stderr}")
            fix_cmd = fix_match.group(1).strip()
            # Parse the printed command with PowerShell's own parser (passing the command via env, never
            # re-quoting in Python) and verify zero parse errors plus exact verbatim command & argument values.
            ps_ast_script = (
                "[Console]::OutputEncoding = [Text.Encoding]::UTF8; "
                "$sdk = 'EXPANDED'; "
                "$tok = $null; $err = $null; "
                "$ast = [System.Management.Automation.Language.Parser]::ParseInput($env:FIX_CMD, [ref]$tok, [ref]$err); "
                "if ($err.Count -gt 0) { throw ('Parse errors: ' + ($err -join '; ')) }; "
                "$stmts = @($ast.EndBlock.Statements); "
                "if ($stmts.Count -ne 1) { throw ('Expected 1 top-level statement, got ' + $stmts.Count) }; "
                "$pipe = $stmts[0] -as [System.Management.Automation.Language.PipelineAst]; "
                "if (-not $pipe -or $pipe.PipelineElements.Count -ne 1) { throw 'Expected single top-level pipeline command' }; "
                "$cmdAst = $pipe.PipelineElements[0] -as [System.Management.Automation.Language.CommandAst]; "
                "if (-not $cmdAst) { throw 'Expected top-level CommandAst' }; "
                "$vals = @($cmdAst.CommandElements | ForEach-Object { if ($_ -is [System.Management.Automation.Language.CommandParameterAst]) { $_.Extent.Text } else { $_.SafeGetValue() } }); "
                "$vals | ConvertTo-Json -Compress"
            )
            ps_eval = run_pwsh(["-Command", ps_ast_script], env={"FIX_CMD": fix_cmd})
            self.assertEqual(ps_eval.returncode, 0, ps_eval.stdout + ps_eval.stderr)
            parsed_vals = json.loads(ps_eval.stdout.strip())
            self.assertEqual(
                parsed_vals,
                [os.path.abspath(str(junc_exe)), "-m", "pip", "install", "-r", tricky_req],
            )
        finally:
            if py_junc.exists():
                os.rmdir(py_junc)

        # 3. A working interpreter inside Microsoft\WindowsApps IS selected by check-all.ps1 (probed, not
        # skipped by path), while a failing Store alias falls back to reskit/python/python.exe.
        winapps_ok = self.tmp / "Microsoft" / "WindowsApps"
        winapps_ok.mkdir(parents=True)
        (winapps_ok / "python.cmd").write_text('@"%TARGET_PY%" %*\r\n', encoding="utf-8")
        mapping_ok = self._pass_overrides()
        del mapping_ok["brand assets"]
        ov_ok = self._write_overrides(mapping_ok)
        proc_ok = run_pwsh(
            [
                "-File", str(CHECK_ALL),
                "-SkipBuild",
                "-LogDir", str(self.tmp / "winapps-ok-logs"),
                "-GateOverridesJson", str(ov_ok),
            ],
            env={
                "PATH": str(winapps_ok) + os.pathsep + r"C:\Windows\System32" + os.pathsep + r"C:\Program Files\PowerShell\7",
                "TARGET_PY": os.path.abspath(sys.executable),
            },
        )
        self.assertEqual(proc_ok.returncode, 0, proc_ok.stdout + proc_ok.stderr)
        self.assertRegex(proc_ok.stdout, r"brand assets\s+ok")

        reskit_py = ROOT / "reskit" / "python" / "python.exe"
        if reskit_py.is_file():
            # Also exercise the production check-all.ps1 gate from a Unicode-apostrophe RepoRoot
            # (O’Brien SDK) with a failing PATH alias so check-all.ps1 falls back to reskit Python
            # and preserves UTF-8 bytes through its native-command capture without CP437 mojibake.
            unicode_repo = self.tmp / "O\u2019Brien SDK"
            unicode_repo.mkdir()
            shutil.copytree(ROOT / "brand", unicode_repo / "brand")
            (unicode_repo / "reskit").mkdir()
            reskit_junc = unicode_repo / "reskit" / "python"
            _make_junction(reskit_junc, (ROOT / "reskit" / "python").resolve())
            unicode_req = str((unicode_repo / "brand" / "requirements.txt").resolve())
            try:
                fake_bin = self.tmp / "failing-apps" / "Microsoft" / "WindowsApps"
                fake_bin.mkdir(parents=True)
                (fake_bin / "python.cmd").write_text("@exit /b 9009\r\n", encoding="utf-8")
                (fake_bin / "python3.cmd").write_text("@exit /b 9009\r\n", encoding="utf-8")
                (fake_bin / "py.cmd").write_text("@exit /b 9009\r\n", encoding="utf-8")
                mapping = self._pass_overrides()
                del mapping["brand assets"]
                ov = self._write_overrides(mapping)
                proc = run_pwsh(
                    [
                        "-File", str(CHECK_ALL),
                        "-RepoRoot", str(unicode_repo),
                        "-SkipBuild",
                        "-LogDir", str(self.tmp / "store-alias-logs"),
                        "-GateOverridesJson", str(ov),
                    ],
                    env={
                        "PATH": str(fake_bin) + os.pathsep + r"C:\Windows\System32" + os.pathsep + r"C:\Program Files\PowerShell\7",
                        "PYTHONUTF8": "0",
                    },
                )
                self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
                self.assertRegex(proc.stdout, r"brand assets\s+FAILED")
                self.assertIn("resvg_py", proc.stdout)
                self.assertIn("pillow", proc.stdout)
                self.assertIn("reskit", proc.stdout.lower())
                fallback_match = re.search(r"(?m)^\s*fix\s*:\s*(.+)$", proc.stdout)
                self.assertIsNotNone(fallback_match, f"missing fix line in fallback output:\n{proc.stdout}")
                ps_fallback = run_pwsh(["-Command", ps_ast_script], env={"FIX_CMD": fallback_match.group(1).strip()})
                self.assertEqual(ps_fallback.returncode, 0, ps_fallback.stdout + ps_fallback.stderr)
                self.assertEqual(
                    json.loads(ps_fallback.stdout.strip()),
                    ["python", "-m", "pip", "install", "-r", unicode_req],
                )
            finally:
                if reskit_junc.exists():
                    os.rmdir(reskit_junc)

        # 4. Invoking check-all.ps1 in-process preserves caller PYTHONIOENCODING on both -PrintPlanJson
        # and full gate runs.
        preserve_ov = self._write_overrides(self._pass_overrides())
        preserve_script = (
            "$env:PYTHONIOENCODING = 'cp1252'; "
            "& $env:CHECK_ALL_PATH -PrintPlanJson | Out-Null; "
            "$afterPlan = $env:PYTHONIOENCODING; "
            "& $env:CHECK_ALL_PATH -SkipBuild -LogDir $env:PRESERVE_LOGS -GateOverridesJson $env:PRESERVE_OV | Out-Null; "
            "$afterRun = $env:PYTHONIOENCODING; "
            "Write-Output ($afterPlan + '|' + $afterRun)"
        )
        preserve_proc = run_pwsh(
            ["-Command", preserve_script],
            env={
                "CHECK_ALL_PATH": str(CHECK_ALL),
                "PRESERVE_LOGS": str(self.tmp / "preserve-logs"),
                "PRESERVE_OV": str(preserve_ov),
            },
        )
        self.assertEqual(preserve_proc.returncode, 0, preserve_proc.stdout + preserve_proc.stderr)
        last_line = preserve_proc.stdout.strip().splitlines()[-1].strip()
        self.assertEqual(last_line, "cp1252|cp1252")

    def test_workflow_triggers_and_pinned_actions(self):
        text = WORKFLOW.read_text(encoding="utf-8")
        self.assertRegex(text, r"(?m)^  push:\s*\n  pull_request:")
        self.assertIn("prove_red:", text)
        self.assertIn("cancel-in-progress: false", text)
        self.assertIn("fetch-depth: 0", text)
        uses = re.findall(r"uses:\s*([^\s#]+)", text)
        self.assertTrue(uses, "no actions found in gates.yml")
        for ref in uses:
            self.assertRegex(ref, r"@[0-9a-f]{40}$", f"action not pinned by 40-char SHA: {ref}")


if __name__ == "__main__":
    unittest.main()
