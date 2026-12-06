# Runs both D00 T01 section 10 hardening checks and fails independently if either fails.
param(
    [string]$RepoRoot = (Split-Path -Parent $PSScriptRoot),
    [string]$CtestExe = '',
    [string]$PythonExe = 'python',
    [string]$TargetExe = ''
)

$ErrorActionPreference = 'Stop'

if (-not $CtestExe) {
    $CtestExe = Join-Path $RepoRoot 'reskit\cmake\bin\ctest.exe'
}
if (-not $TargetExe) {
    $TargetExe = Join-Path $RepoRoot 'build\release\tests\resolute_tests.exe'
}

& $CtestExe --preset release -L hardening --output-on-failure
if ($LASTEXITCODE -ne 0) {
    $rc = $LASTEXITCODE
    [Console]::Error.WriteLine("hardening gate: oob_probe CTest failed (exit $rc)")
    exit $rc
}

& $PythonExe (Join-Path $RepoRoot 'scripts\hardening-check.py') $TargetExe
if ($LASTEXITCODE -ne 0) {
    $rc = $LASTEXITCODE
    [Console]::Error.WriteLine("hardening gate: hardening-check.py failed (exit $rc)")
    exit $rc
}

exit 0
