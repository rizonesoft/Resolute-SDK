import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent


def _load_todo_graph():
    scripts_dir = str(REPO_ROOT / "scripts")
    lib_dir = str(REPO_ROOT / "scripts" / "lib")
    if scripts_dir not in sys.path:
        sys.path.insert(0, scripts_dir)
    if lib_dir not in sys.path:
        sys.path.insert(0, lib_dir)
    spec = importlib.util.spec_from_file_location("todo_graph", REPO_ROOT / "scripts" / "lib" / "todo_graph.py")
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules["todo_graph"] = mod
    spec.loader.exec_module(mod)
    return mod


todo_graph = _load_todo_graph()


class PlanRecordPreBuildRefinementTests(unittest.TestCase):
    def _init_repo(self, root: Path) -> None:
        def git(*args: str) -> None:
            subprocess.run(["git", *args], cwd=root, check=True, capture_output=True, text=True)

        git("init")
        git("config", "user.email", "test@example.com")
        git("config", "user.name", "Test")
        (root / "todo" / "01-design").mkdir(parents=True)
        (root / "docs" / "reviews" / "01-design").mkdir(parents=True)
        (root / "todo" / "plan.json").write_text('{"layout": {"receipts": "docs/reviews"}}\n', encoding="utf-8")

    def _commit(self, root: Path, msg: str, files: dict[str, str]) -> str:
        for rel, content in files.items():
            p = root / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(content, encoding="utf-8")
        subprocess.run(["git", "add", "-A"], cwd=root, check=True, capture_output=True)
        subprocess.run(["git", "commit", "-m", msg], cwd=root, check=True, capture_output=True)
        proc = subprocess.run(["git", "rev-parse", "HEAD"], cwd=root, check=True, capture_output=True, text=True)
        return proc.stdout.strip()

    def _write_plan_review(self, root: Path, report_rel: str, candidate: str) -> None:
        dispatch = todo_graph.review_dispatch()
        report_path = root / report_rel
        if report_path.exists():
            report_path.unlink()
        dispatch.record_completion(
            report_path,
            {
                "writer": "agy",
                "reviewer": "astra",
                "cli": "codex",
                "model": "gpt-6.2-astra",
                "effort": "medium",
                "lenses": ["plan"],
                "failover": [],
                "review": "LENS plan: clean\nHIGHEST: none\nPLAN: complete\nOVERALL: approve\n",
            },
            "2026-12-06T17:41:42Z",
            candidate,
            "plan",
        )

    def test_plan_only_refinement_between_started_and_plan_review_is_accepted(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._init_repo(root)
            start_sha = self._commit(
                root,
                "start",
                {"todo/01-design/TODO-01-x.md": "## 4. Demo\n\n> **Started:** 2026-12-06T17:00:00Z\n"},
            )
            refined_sha = self._commit(
                root,
                "fold incomplete plan findings",
                {
                    "todo/01-design/TODO-01-x.md": "## 4. Demo\n\n> **Started:** 2026-12-06T17:00:00Z\n\nRefined.\n",
                    "docs/reviews/01-design/D01-T01-s4.md": "placeholder\n",
                },
            )
            report_rel = "docs/reviews/01-design/D01-T01-s4.md"
            self._write_plan_review(root, report_rel, refined_sha)
            rec = todo_graph.plan_record(root, report_rel, "D01 T01 §4", start=start_sha)
            self.assertEqual(rec["candidate"], refined_sha)

    def test_code_change_between_started_and_plan_review_is_still_refused(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._init_repo(root)
            start_sha = self._commit(
                root,
                "start",
                {"todo/01-design/TODO-01-x.md": "## 4. Demo\n\n> **Started:** 2026-12-06T17:00:00Z\n"},
            )
            code_sha = self._commit(
                root,
                "code before plan",
                {"src/app.cpp": "int main() { return 0; }\n"},
            )
            report_rel = "docs/reviews/01-design/D01-T01-s4.md"
            self._write_plan_review(root, report_rel, code_sha)
            with self.assertRaises(todo_graph.Refused) as ctx:
                todo_graph.plan_record(root, report_rel, "D01 T01 §4", start=start_sha)
            self.assertIn("review the plan before the build", str(ctx.exception))


if __name__ == "__main__":
    unittest.main()
