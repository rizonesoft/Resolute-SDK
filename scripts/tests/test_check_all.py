"""Unit tests for scripts/check-all.ps1, scripts/ci-gate-summary.ps1, and gates.yml (D00 T01 s4)."""

from __future__ import annotations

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
    "reviewers pin",
    "agent tiers",
    "scripts unit tests",
    "toolchain",
]

BLOCKING_GATES = EXPECTED_GATES[:-1]
SKIP_BUILD_GATES = {
    "build Debug",
    "build Release",
    "tidy ratchet",
    "tests debug",
    "tests release",
}


def run_pwsh(args: list[str], cwd: Path = ROOT, env: dict[str, str] | None = None) -> subprocess.CompletedProcess:
    full_env = dict(os.environ)
    if env:
        full_env.update(env)
    return subprocess.run(
        ["pwsh", "-NoProfile", *args],
        cwd=cwd,
        env=full_env,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=120,
    )


class CheckAllTests(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="check-all-test-"))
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

    def test_script_defines_exact_gates_pinned_ctest_and_child_logdir(self):
        text = CHECK_ALL.read_text(encoding="utf-8")
        names = re.findall(r"Invoke-Gate\s+-Name\s+'([^']+)'", text)
        self.assertEqual(names, BLOCKING_GATES)
        self.assertIn(r"reskit\cmake\bin\ctest.exe", text)
        self.assertIn("-Config Debug -LogDir (Join-Path $LogDir 'build-debug')", text)
        self.assertIn("-Config Release -LogDir (Join-Path $LogDir 'build-release')", text)
        self.assertIn("-ClearUpdateGoldens", text)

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
        self.assertIn("check-all: 13 gate(s) ok", proc.stdout)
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
                self.assertIn("check-all: 1 of 13 gate(s) FAILED", proc.stdout)
                self.assertIn(f"--- {gate}: last 25 lines of", proc.stdout)
                self.assertIn("line-40", proc.stdout)
                self.assertNotIn("line-1\n", proc.stdout)

    def test_skip_build_contract(self):
        mapping = self._pass_overrides()
        # Skipped gates must never execute; poison them to exit 9 if invoked.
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
        self.assertIn("check-all: 8 gate(s) ok, 5 skipped (-SkipBuild)", proc.stdout)
        for g in SKIP_BUILD_GATES:
            self.assertRegex(proc.stdout, rf"{re.escape(g)}\s+skipped\s+0\.0s\s+-SkipBuild")

    def test_clears_resolute_update_goldens_for_ctest_children(self):
        mapping = self._pass_overrides()
        check_env = [
            sys.executable,
            "-c",
            "import os, sys; v = os.environ.get('RESOLUTE_UPDATE_GOLDENS'); "
            "print(f'VAL={v!r}'); sys.exit(0 if v is None else 2)",
        ]
        mapping["tests debug"] = check_env
        mapping["tests release"] = check_env
        ov = self._write_overrides(mapping)
        proc = run_pwsh(
            [
                "-File", str(CHECK_ALL),
                "-LogDir", str(self.log_dir),
                "-GateOverridesJson", str(ov),
            ],
            env={"RESOLUTE_UPDATE_GOLDENS": "1"},
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("check-all: 13 gate(s) ok", proc.stdout)

    def test_advisory_toolchain_exit_mappings_offline(self):
        cases = [
            (0, "print('toolchain-latest: all 4 pin(s) current')", "ok", "all pins current", 0),
            (1, "print('toolchain-latest: cmake is behind, pinned 4.4.3, latest 4.5.0')", "behind", "cmake is behind, pinned 4.4.3, latest 4.5.0", 0),
            (2, "print('toolchain-latest: cmake is behind, pinned 4.4.3, latest 4.5.0')\nprint('toolchain-latest: could not reach upstream for ninja')", "unknown", "upstream unreachable; currency not checked, not current; cmake is behind, pinned 4.4.3, latest 4.5.0", 0),
            (3, "print('toolchain-latest: toolchain.json could not be parsed')", "FAILED", "toolchain-latest exited 3", 1),
        ]
        for tc_code, py_body, expected_status, expected_detail, expected_exit in cases:
            with self.subTest(tc_code=tc_code):
                mapping = self._pass_overrides()
                mapping["toolchain"] = [
                    sys.executable,
                    "-c",
                    f"import sys\n{py_body}\nsys.exit({tc_code})",
                ]
                ov = self._write_overrides(mapping)
                proc = run_pwsh([
                    "-File", str(CHECK_ALL),
                    "-LogDir", str(self.tmp / f"tc-{tc_code}"),
                    "-GateOverridesJson", str(ov),
                ])
                self.assertEqual(proc.returncode, expected_exit, proc.stdout + proc.stderr)
                self.assertRegex(proc.stdout, rf"toolchain\s+{expected_status}\s+[0-9.]+s")
                self.assertIn(expected_detail, proc.stdout)

    def test_ci_gate_summary_renders_table_and_failed_log(self):
        self.log_dir.mkdir(parents=True, exist_ok=True)
        (self.log_dir / "gate-tests-debug.log").write_text("first-line\nfailing-assert\n", encoding="utf-8")
        out_txt = self.log_dir / "check-all-output.txt"
        out_txt.write_text(
            "  tests debug          FAILED          1.2s\n"
            "  --- tests debug: last 25 lines of gate-tests-debug.log ---\n"
            "  failing-assert\n",
            encoding="utf-8",
        )
        proc = run_pwsh([
            "-File", str(SUMMARY),
            "-Output", str(out_txt),
            "-LogDir", str(self.log_dir),
        ])
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("### Failed gate: tests debug", proc.stdout)
        self.assertIn("failing-assert", proc.stdout)

    def test_workflow_triggers_and_pinned_actions(self):
        text = WORKFLOW.read_text(encoding="utf-8")
        # Push must trigger on all branches (no branches filter immediately under push:).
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
