"""Regression tests for scripts/start-run.ps1 shortcut generation and Windows Terminal title locking."""

import pathlib
import subprocess
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
START_RUN = ROOT / "scripts" / "start-run.ps1"
CREATE_NO_WINDOW = getattr(subprocess, "CREATE_NO_WINDOW", 0)


class StartRunShortcutTests(unittest.TestCase):
    def _run_dry(self, extra_args):
        return subprocess.run(
            ["pwsh", "-NoLogo", "-NoProfile", "-File", str(START_RUN), "-InstallShortcut", "-DryRun", *extra_args],
            capture_output=True,
            text=True,
            timeout=30,
            creationflags=CREATE_NO_WINDOW,
        )

    def test_wt_shortcut_locks_tab_title_and_suppresses_application_title(self):
        fake_wt = r"C:\Fake\wt.exe"
        res = self._run_dry(["-WtPath", fake_wt])
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertIn(
            f'target: {fake_wt} new-tab --title "Resolute-SDK Gemini campaign" --suppressApplicationTitle -d "{ROOT}"',
            res.stdout,
        )
        self.assertIn(
            f'target: {fake_wt} new-tab --title "Resolute-SDK Claude campaign" --suppressApplicationTitle -d "{ROOT}"',
            res.stdout,
        )

    def test_wt_none_falls_back_to_direct_pwsh(self):
        res = self._run_dry(["-WtPath", "none"])
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertNotIn("--suppressApplicationTitle", res.stdout)
        self.assertIn('-NoLogo -NoExit -NoProfile -File', res.stdout)


if __name__ == "__main__":
    unittest.main()
