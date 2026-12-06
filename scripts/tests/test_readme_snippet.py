"""Tests for the README.md PowerShell launcher verification block (D00 T01 section 12)."""

from __future__ import annotations

import importlib.util
import os
import re
import shutil
import subprocess
import unittest
from pathlib import Path

SDK_ROOT = Path(__file__).resolve().parents[2]
README_PATH = SDK_ROOT / "README.md"


def _load_cmake_policies():
    path = Path(__file__).resolve().with_name("test_cmake_policies.py")
    spec = importlib.util.spec_from_file_location("sdk_cmake_policies_for_readme_test", path)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


_CMAKE_MOD = _load_cmake_policies()


def _extract_launcher_snippet() -> str:
    text = README_PATH.read_text(encoding="utf-8")
    blocks = re.findall(r"```powershell\r?\n(.*?)\r?\n```", text, flags=re.DOTALL)
    matches = [b for b in blocks if "Push-Location ..\\Resolute" in b]
    if len(matches) != 1:
        raise AssertionError(f"expected exactly 1 launcher verification powershell block in README.md, found {len(matches)}")
    return matches[0]


def _extract_recovery_line(snippet: str) -> str:
    for line in snippet.splitlines():
        stripped = line.strip()
        if stripped.startswith("# if ($parked)"):
            return stripped.lstrip("# ").strip()
    raise AssertionError("could not find commented recovery line '# if ($parked) ...' in README.md snippet")


def _run_pwsh(script: str, cwd: Path, timeout: int = 30) -> subprocess.CompletedProcess[str]:
    return _CMAKE_MOD._run(["pwsh", "-NoProfile", "-Command", script], cwd=cwd, timeout=timeout)


class ReadmeLauncherSnippetTests(unittest.TestCase):
    def setUp(self) -> None:
        self._td_cm = _CMAKE_MOD._tempdir()
        self.tmp = self._td_cm.__enter__()

    def tearDown(self) -> None:
        # Remove any junction before rmtree so temporary cleanup is always clean.
        junc = self.tmp / "Resolute" / "sdk"
        if junc.is_symlink() or (junc.exists() and junc.is_junction()):
            os.rmdir(junc)
        self._td_cm.__exit__(None, None, None)

    def test_missing_resolute_directory_restores_preference_and_surfaces_error(self) -> None:
        snippet = _extract_launcher_snippet()
        sdk_dir = self.tmp / "Resolute-SDK"
        sdk_dir.mkdir()
        snippet_file = self.tmp / "snippet.ps1"
        snippet_file.write_text(snippet, encoding="utf-8")

        for start_pref in ("Continue", "SilentlyContinue"):
            with self.subTest(start_pref=start_pref):
                driver = f"""
$ErrorActionPreference = '{start_pref}'
$caught = ''
try {{
    . '{snippet_file}'
}} catch {{
    $caught = $_.Exception.Message
}}
Write-Output "CAUGHT=$($caught.Length -gt 0)"
Write-Output "AFTER=$ErrorActionPreference"
Write-Output "PWD=$((Get-Location).Path)"
"""
                proc = _run_pwsh(driver, cwd=sdk_dir)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn("CAUGHT=True", proc.stdout, proc.stdout)
                self.assertIn(f"AFTER={start_pref}", proc.stdout, proc.stdout)
                self.assertIn(f"PWD={sdk_dir}", proc.stdout, proc.stdout)

    def test_nonterminating_cmdlet_error_stops_before_next_step_and_restores_preference(self) -> None:
        """If scripts/sdk.ps1 exits 0 without creating sdk/, Get-Item fails non-terminatingly unless Stop is active."""
        snippet = _extract_launcher_snippet()
        sdk_dir = self.tmp / "Resolute-SDK"
        resolute_dir = self.tmp / "Resolute"
        sdk_dir.mkdir()
        resolute_dir.mkdir()
        snippet_file = self.tmp / "snippet.ps1"
        snippet_file.write_text(snippet, encoding="utf-8")

        for start_pref in ("Continue", "SilentlyContinue"):
            with self.subTest(start_pref=start_pref):
                driver = f"""
$ErrorActionPreference = '{start_pref}'
$global:Steps = @()
function global:pwsh {{
    param([Parameter(ValueFromRemainingArguments=$true)]$Rest)
    $global:Steps += ($Rest -join ' ')
    $global:LASTEXITCODE = 0
}}
$caught = ''
try {{
    . '{snippet_file}'
}} catch {{
    $caught = $_.Exception.Message
}}
Write-Output "CAUGHT=$($caught.Length -gt 0)"
Write-Output "STEPS=$($global:Steps -join '|')"
Write-Output "AFTER=$ErrorActionPreference"
Write-Output "PWD=$((Get-Location).Path)"
"""
                proc = _run_pwsh(driver, cwd=sdk_dir)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn("CAUGHT=True", proc.stdout, proc.stdout)
                self.assertIn("STEPS=scripts/sdk.ps1", proc.stdout, proc.stdout)
                self.assertNotIn("build.ps1", proc.stdout, proc.stdout)
                self.assertIn(f"AFTER={start_pref}", proc.stdout, proc.stdout)
                self.assertIn(f"PWD={sdk_dir}", proc.stdout, proc.stdout)

    def test_success_preserves_preference_and_parks_and_recovers_existing_sdk_clone(self) -> None:
        snippet = _extract_launcher_snippet()
        recovery_line = _extract_recovery_line(snippet)
        sdk_dir = self.tmp / "Resolute-SDK"
        resolute_dir = self.tmp / "Resolute"
        sdk_dir.mkdir()
        resolute_dir.mkdir()
        snippet_file = self.tmp / "snippet.ps1"
        snippet_file.write_text(snippet, encoding="utf-8")

        for start_pref in ("Continue", "SilentlyContinue"):
            with self.subTest(start_pref=start_pref):
                # Fresh parked clone fixture for each starting preference.
                for name in ("sdk", "sdk.bak"):
                    p = resolute_dir / name
                    if p.is_symlink() or (p.exists() and p.is_junction()):
                        os.rmdir(p)
                    elif p.exists():
                        shutil.rmtree(p)
                (resolute_dir / "sdk").mkdir()
                (resolute_dir / "sdk" / "sentinel.txt").write_text("original-clone", encoding="utf-8")

                driver = f"""
$ErrorActionPreference = '{start_pref}'
$global:Steps = @()
function global:pwsh {{
    param([Parameter(ValueFromRemainingArguments=$true)]$Rest)
    $cmd = $Rest -join ' '
    $global:Steps += $cmd
    if ($cmd -eq 'scripts/sdk.ps1') {{
        New-Item -ItemType Junction -Path sdk -Target $env:RESOLUTE_SDK_DIR | Out-Null
    }}
    $global:LASTEXITCODE = 0
}}
function global:sdk\\reskit\\cmake\\bin\\ctest.exe {{
    param([Parameter(ValueFromRemainingArguments=$true)]$Rest)
    $global:Steps += ('ctest ' + ($Rest -join ' '))
    $global:LASTEXITCODE = 0
}}
. '{snippet_file}'
Write-Output "AFTER=$ErrorActionPreference"
Write-Output "PARKED=$parked"
Write-Output "STEPS=$($global:Steps -join '|')"
Write-Output "PWD=$((Get-Location).Path)"
Push-Location '{resolute_dir}'
try {{
    {recovery_line}
}} finally {{
    Pop-Location
}}
Write-Output "RESTORED=$(Test-Path -LiteralPath '{resolute_dir}\\sdk\\sentinel.txt')"
Write-Output "BAK_GONE=$(-not (Test-Path -LiteralPath '{resolute_dir}\\sdk.bak'))"
"""
                proc = _run_pwsh(driver, cwd=sdk_dir)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn(f"AFTER={start_pref}", proc.stdout, proc.stdout)
                self.assertIn("PARKED=True", proc.stdout, proc.stdout)
                self.assertIn("STEPS=scripts/sdk.ps1|scripts/build.ps1 -All -Config Debug|ctest --preset debug", proc.stdout, proc.stdout)
                self.assertIn(f"PWD={sdk_dir}", proc.stdout, proc.stdout)
                self.assertIn("RESTORED=True", proc.stdout, proc.stdout)
                self.assertIn("BAK_GONE=True", proc.stdout, proc.stdout)


if __name__ == "__main__":
    unittest.main()
