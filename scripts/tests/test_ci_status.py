"""Unit tests for scripts/ci_status.py --commit strict matching (D00 T01 s4)."""

from __future__ import annotations

import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import ci_status

CANDIDATE = "a" * 40
OLDER = "b" * 40


class CommitStatusTests(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="ci-status-test-"))
        wf_dir = self.tmp / ".github" / "workflows"
        wf_dir.mkdir(parents=True)
        (wf_dir / "gates.yml").write_text("name: gates\n", encoding="utf-8")

    def tearDown(self):
        import shutil
        shutil.rmtree(self.tmp, ignore_errors=True)

    def _run(self, runs_by_cmd, extra_args=None, root=None):
        seen_cmds = []

        def fake_runner(args):
            seen_cmds.append(list(args))
            if args[:2] == ["run", "list"]:
                return 0, json.dumps(runs_by_cmd.get("list", [])), ""
            if args[:2] == ["run", "view"]:
                return 0, json.dumps(runs_by_cmd.get("view", {"jobs": []})), ""
            return 1, "", f"unexpected args: {args}"

        buf = io.StringIO()
        argv = ["--commit", CANDIDATE] + (extra_args or [])
        with redirect_stdout(buf):
            code = ci_status.main(argv, runner=fake_runner, root=root or self.tmp)
        self.last_cmds = seen_cmds
        return code, buf.getvalue()

    def test_workflow_dispatch_only_does_not_certify_commit(self):
        code, out = self._run({
            "list": [
                {
                    "databaseId": 1004,
                    "headSha": CANDIDATE,
                    "status": "completed",
                    "conclusion": "success",
                    "url": "https://example.invalid/1004",
                    "createdAt": "2026-12-01T00:10:00Z",
                    "event": "workflow_dispatch",
                    "attempt": 1,
                }
            ]
        })
        self.assertEqual(code, 1, out)
        self.assertIn("missing", out)
        self.assertTrue(self.last_cmds)
        cmd = self.last_cmds[0]
        self.assertIn("--branch", cmd)
        self.assertIn("main", cmd)
        self.assertIn("--event", cmd)
        self.assertIn("push", cmd)

    def test_zero_workflows_fails_strict_commit_mode(self):
        empty = Path(tempfile.mkdtemp(prefix="ci-status-empty-"))
        try:
            code, out = self._run({}, root=empty)
            self.assertEqual(code, 1, out)
            self.assertIn("no CI workflow", out)
        finally:
            import shutil
            shutil.rmtree(empty, ignore_errors=True)

    def test_matching_success_push_passes_and_prints_url(self):
        url = "https://github.com/rizonesoft/Resolute-SDK/actions/runs/1001"
        code, out = self._run({
            "list": [
                {
                    "databaseId": 1001,
                    "headSha": CANDIDATE,
                    "status": "completed",
                    "conclusion": "success",
                    "url": url,
                    "createdAt": "2026-12-01T00:10:00Z",
                    "event": "push",
                    "attempt": 1,
                }
            ]
        })
        self.assertEqual(code, 0, out)
        self.assertIn(url, out)
        self.assertIn("success", out)

    def test_older_success_with_queued_candidate_fails(self):
        code, out = self._run({
            "list": [
                {
                    "databaseId": 1000,
                    "headSha": OLDER,
                    "status": "completed",
                    "conclusion": "success",
                    "url": "https://example.invalid/1000",
                    "createdAt": "2026-12-01T00:05:00Z",
                    "event": "push",
                    "attempt": 1,
                },
                {
                    "databaseId": 1002,
                    "headSha": CANDIDATE,
                    "status": "queued",
                    "conclusion": "",
                    "url": "https://example.invalid/1002",
                    "createdAt": "2026-12-01T00:10:00Z",
                    "event": "push",
                    "attempt": 1,
                },
            ]
        })
        self.assertEqual(code, 1, out)
        self.assertIn("pending", out)

    def test_missing_candidate_run_fails(self):
        code, out = self._run({
            "list": [
                {
                    "databaseId": 1000,
                    "headSha": OLDER,
                    "status": "completed",
                    "conclusion": "success",
                    "url": "https://example.invalid/1000",
                    "createdAt": "2026-12-01T00:05:00Z",
                    "event": "push",
                    "attempt": 1,
                }
            ]
        })
        self.assertEqual(code, 1, out)
        self.assertIn("missing", out)

    def test_skipped_and_neutral_candidate_fail(self):
        for conclusion in ("skipped", "neutral", "cancelled", "failure"):
            with self.subTest(conclusion=conclusion):
                code, out = self._run({
                    "list": [
                        {
                            "databaseId": 1003,
                            "headSha": CANDIDATE,
                            "status": "completed",
                            "conclusion": conclusion,
                            "url": f"https://example.invalid/{conclusion}",
                            "createdAt": "2026-12-01T00:10:00Z",
                            "event": "push",
                            "attempt": 1,
                        }
                    ],
                    "view": {"jobs": [{"name": "gates", "status": "completed", "conclusion": "failure", "url": "https://example.invalid/job"}]},
                })
                self.assertEqual(code, 1, out)
                self.assertIn(conclusion, out)


if __name__ == "__main__":
    unittest.main()
