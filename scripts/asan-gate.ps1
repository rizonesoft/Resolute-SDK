# Configures, builds, and tests the AddressSanitizer preset (D00 T01 section 11).
# Wraps the heavy build/test steps through `bosun run --` when `bosun` is installed.
param(
    [string]$RepoRoot = (Split-Path -Parent $PSScriptRoot),
    [string]$CmakeExe = '',
    [string]$CtestExe = '',
    [string]$BosunExe = '',
    [switch]$NoBosun
)

$ErrorActionPreference = 'Stop'

if (-not $CmakeExe) {
    $CmakeExe = Join-Path $RepoRoot 'reskit\cmake\bin\cmake.exe'
}
if (-not $CtestExe) {
    $CtestExe = Join-Path $RepoRoot 'reskit\cmake\bin\ctest.exe'
}
if (-not $NoBosun -and -not $BosunExe) {
    $cmd = Get-Command bosun -ErrorAction SilentlyContinue
    if ($cmd) {
        $BosunExe = $cmd.Source
    }
}

function Invoke-Step {
    param(
        [string]$Label,
        [string]$Exe,
        [string[]]$StepArgs
    )
    if ($BosunExe -and -not $NoBosun) {
        & $BosunExe run -- $Exe @StepArgs
    } else {
        & $Exe @StepArgs
    }
    if ($LASTEXITCODE -ne 0) {
        $rc = $LASTEXITCODE
        [Console]::Error.WriteLine("asan gate: $Label failed (exit $rc)")
        exit $rc
    }
}

$prevUpdateGoldens = $env:RESOLUTE_UPDATE_GOLDENS
$hadUpdateGoldens = Test-Path Env:RESOLUTE_UPDATE_GOLDENS
Push-Location $RepoRoot
try {
    if (Test-Path Env:RESOLUTE_UPDATE_GOLDENS) {
        Remove-Item Env:RESOLUTE_UPDATE_GOLDENS
    }
    Invoke-Step -Label 'cmake configure asan' -Exe $CmakeExe -StepArgs @('--preset', 'asan')
    Invoke-Step -Label 'cmake build asan' -Exe $CmakeExe -StepArgs @('--build', '--preset', 'asan')
    Invoke-Step -Label 'ctest asan' -Exe $CtestExe -StepArgs @('--preset', 'asan', '--output-on-failure')
} finally {
    Pop-Location
    if ($hadUpdateGoldens) {
        $env:RESOLUTE_UPDATE_GOLDENS = $prevUpdateGoldens
    } elseif (Test-Path Env:RESOLUTE_UPDATE_GOLDENS) {
        Remove-Item Env:RESOLUTE_UPDATE_GOLDENS
    }
}

exit 0
