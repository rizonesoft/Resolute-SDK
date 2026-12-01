<#
.SYNOPSIS
    Run every Resolute-SDK gate in one command (MIT-original, D00 T01 s4).

.DESCRIPTION
    Executes the repository's 13 ordered gates from the repository root,
    writes full per-gate logs into a scratch directory outside the checkout
    (or -LogDir when provided, passed through to child build.ps1 calls),
    clears RESOLUTE_UPDATE_GOLDENS for CTest children so verification runs
    never overwrite tracked goldens, prints one summary line per gate, and
    prints only the last 25 lines plus full log path for failed gates.

.PARAMETER SkipBuild
    Skip build Debug, build Release, tidy ratchet, tests debug, and tests
    release. Skipped gates are reported as 'skipped' with detail '-SkipBuild'
    and are never folded into the 'ok' count.

.PARAMETER LogDir
    Directory for per-gate logs and child build logs. Defaults to
    R:\scratch\resolute-sdk-gate-logs when R:\scratch exists, else
    <Temp>\resolute-sdk-gate-logs.

.PARAMETER TidyBase
    Optional git base revision forwarded to scripts/tidy-ratchet.py --base.

.PARAMETER AllowInitialBaseline
    Forward --allow-initial-baseline to scripts/tidy-ratchet.py.

.PARAMETER RepoRoot
    Optional repository root override (for isolated tests).

.PARAMETER GateOverridesJson
    Optional JSON file mapping gate names to command arrays (for isolated tests).
#>

[CmdletBinding()]
param(
    [switch]$SkipBuild,
    [string]$LogDir = '',
    [string]$TidyBase = '',
    [switch]$AllowInitialBaseline,
    [string]$RepoRoot = '',
    [string]$GateOverridesJson = ''
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if ($PSVersionTable.PSVersion -ge [version]'7.3') {
    $PSNativeCommandUseErrorActionPreference = $false
}

$CallerCwd = (Get-Location).ProviderPath
if (-not $RepoRoot) {
    $RepoRoot = Split-Path $PSScriptRoot -Parent
}
$RepoRoot = [IO.Path]::GetFullPath($RepoRoot, $CallerCwd).TrimEnd('\')

if (-not $LogDir) {
    if (Test-Path -LiteralPath 'R:\scratch') {
        $LogDir = 'R:\scratch\resolute-sdk-gate-logs'
    } else {
        $LogDir = Join-Path ([IO.Path]::GetTempPath()) 'resolute-sdk-gate-logs'
    }
} else {
    $LogDir = [IO.Path]::GetFullPath($LogDir, $CallerCwd)
}

New-Item -ItemType Directory -Force -Path $LogDir | Out-Null

$Overrides = @{}
if ($GateOverridesJson) {
    $ovPath = [IO.Path]::GetFullPath($GateOverridesJson, $CallerCwd)
    $raw = Get-Content -LiteralPath $ovPath -Raw | ConvertFrom-Json
    foreach ($prop in $raw.PSObject.Properties) {
        $Overrides[$prop.Name] = @($prop.Value)
    }
}

$Ctest = Join-Path $RepoRoot 'reskit\cmake\bin\ctest.exe'
$PinnedPython = Join-Path $RepoRoot 'reskit\python\python.exe'
if (Test-Path -LiteralPath $PinnedPython) {
    $StdlibPython = $PinnedPython
} else {
    $found = @('python', 'python3', 'py') | ForEach-Object {
        Get-Command $_ -ErrorAction SilentlyContinue
    } | Select-Object -First 1 -ExpandProperty Source
    if (-not $found) {
        throw 'check-all: no Python found (looked in reskit\python\python.exe, then python, python3, py on PATH); run pwsh scripts/bootstrap.ps1'
    }
    $StdlibPython = $found
    Write-Host "check-all: reskit\python\python.exe not present, using $StdlibPython from PATH" -ForegroundColor Yellow
}

$PathPython = @('python', 'python3', 'py') | ForEach-Object {
    Get-Command $_ -ErrorAction SilentlyContinue
} | Select-Object -First 1 -ExpandProperty Source
$TestPython = if ($PathPython) { $PathPython } else { $StdlibPython }

$NodeCmd = Get-Command 'node' -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty Source
$NodeExe = if ($NodeCmd) { $NodeCmd } else { 'node' }

$results = [System.Collections.ArrayList]::new()

function Invoke-CommandArray {
    param([string[]]$Cmd)
    $exe = $Cmd[0]
    $rest = if ($Cmd.Length -gt 1) { $Cmd[1..($Cmd.Length - 1)] } else { @() }
    & $exe @rest
}

function Invoke-Gate {
    param(
        [string]$Name,
        [string]$LogName,
        [scriptblock]$Command,
        [switch]$Skip,
        [string]$SkipReason = '',
        [string]$DetailPattern = '',
        [switch]$ClearUpdateGoldens
    )

    $log = Join-Path $LogDir "$LogName.log"
    if ($Skip) {
        [void]$results.Add([pscustomobject]@{
            Name    = $Name
            Status  = 'skipped'
            Seconds = 0.0
            Log     = $log
            Detail  = $SkipReason
            Failed  = $false
        })
        return
    }

    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    $hadUpdateGoldens = Test-Path Env:RESOLUTE_UPDATE_GOLDENS
    $savedUpdateGoldens = if ($hadUpdateGoldens) { $env:RESOLUTE_UPDATE_GOLDENS } else { $null }
    try {
        if ($ClearUpdateGoldens -and $hadUpdateGoldens) {
            Remove-Item Env:RESOLUTE_UPDATE_GOLDENS -ErrorAction SilentlyContinue
        }
        $global:LASTEXITCODE = 0
        if ($Overrides.ContainsKey($Name)) {
            $ovCmd = $Overrides[$Name]
            Invoke-CommandArray -Cmd $ovCmd *>&1 | Out-File -FilePath $log -Encoding utf8
            $code = $LASTEXITCODE
        } else {
            & $Command *>&1 | Out-File -FilePath $log -Encoding utf8
            $code = $LASTEXITCODE
        }
    }
    catch {
        $_ | Out-String | Out-File -FilePath $log -Encoding utf8
        $code = 1
    }
    finally {
        if ($ClearUpdateGoldens -and $hadUpdateGoldens) {
            $env:RESOLUTE_UPDATE_GOLDENS = $savedUpdateGoldens
        }
    }
    $clock.Stop()

    $detail = ''
    if ($DetailPattern -and (Test-Path -LiteralPath $log)) {
        $detail = @((Get-Content -LiteralPath $log -ErrorAction SilentlyContinue) |
            Where-Object { $_ -match $DetailPattern } |
            ForEach-Object { ($_ -replace '^tidy-ratchet:\s*', '').Trim() }) -join ' | '
    }

    [void]$results.Add([pscustomobject]@{
        Name    = $Name
        Status  = if ($code -eq 0) { 'ok' } else { 'FAILED' }
        Seconds = [math]::Round($clock.Elapsed.TotalSeconds, 1)
        Log     = $log
        Detail  = $detail
        Failed  = ($code -ne 0)
    })
}

Push-Location $RepoRoot
try {
    Write-Host ''
    Write-Host 'check-all: running every gate' -ForegroundColor Cyan
    Write-Host ''

    Invoke-Gate -Name 'build Debug' -LogName 'gate-build-debug' -Skip:$SkipBuild -SkipReason '-SkipBuild' -Command {
        & pwsh -NoProfile -File (Join-Path $RepoRoot 'scripts\build.ps1') -Config Debug -LogDir (Join-Path $LogDir 'build-debug')
    }

    Invoke-Gate -Name 'build Release' -LogName 'gate-build-release' -Skip:$SkipBuild -SkipReason '-SkipBuild' -Command {
        & pwsh -NoProfile -File (Join-Path $RepoRoot 'scripts\build.ps1') -Config Release -LogDir (Join-Path $LogDir 'build-release')
    }

    Invoke-Gate -Name 'tidy ratchet' -LogName 'gate-tidy-ratchet' -Skip:$SkipBuild -SkipReason '-SkipBuild' -DetailPattern '^tidy-ratchet:\s' -Command {
        $tidyArgs = @(
            (Join-Path $RepoRoot 'scripts\tidy-ratchet.py'),
            '--log', (Join-Path $LogDir 'gate-tidy.log'),
            '--result-json', (Join-Path $LogDir 'gate-tidy-result.json')
        )
        if ($TidyBase) {
            $tidyArgs += @('--base', $TidyBase)
        }
        if ($AllowInitialBaseline) {
            $tidyArgs += '--allow-initial-baseline'
        }
        & $StdlibPython @tidyArgs
    }

    Invoke-Gate -Name 'ratchet self-test' -LogName 'gate-ratchet-selftest' -Command {
        & $StdlibPython (Join-Path $RepoRoot 'scripts\tidy-ratchet.py') --self-test
    }

    Invoke-Gate -Name 'tests debug' -LogName 'gate-tests-debug' -Skip:$SkipBuild -SkipReason '-SkipBuild' -ClearUpdateGoldens -Command {
        & $Ctest --preset debug --output-on-failure
    }

    Invoke-Gate -Name 'tests release' -LogName 'gate-tests-release' -Skip:$SkipBuild -SkipReason '-SkipBuild' -ClearUpdateGoldens -Command {
        & $Ctest --preset release --output-on-failure
    }

    Invoke-Gate -Name 'graph validate' -LogName 'gate-validate' -Command {
        & $StdlibPython (Join-Path $RepoRoot 'scripts\todo-graph.py') validate
    }

    Invoke-Gate -Name 'plan --check' -LogName 'gate-plan' -Command {
        & $StdlibPython (Join-Path $RepoRoot 'scripts\todo-graph.py') plan --check
    }

    Invoke-Gate -Name 'design lint' -LogName 'gate-design-lint' -Command {
        & $StdlibPython (Join-Path $RepoRoot 'scripts\design-lint.py')
    }

    Invoke-Gate -Name 'reviewers pin' -LogName 'gate-reviewers-pin' -Command {
        & $StdlibPython (Join-Path $RepoRoot 'scripts\review_pin.py') --check
    }

    Invoke-Gate -Name 'agent tiers' -LogName 'gate-agent-tiers' -Command {
        & $NodeExe (Join-Path $RepoRoot 'scripts\verify-agent-tiers.mjs')
    }

    Invoke-Gate -Name 'scripts unit tests' -LogName 'gate-scripts-unittests' -Command {
        & $TestPython -m unittest discover -s (Join-Path $RepoRoot 'scripts\tests')
    }

    # Advisory toolchain currency gate: 0=ok, 1=behind (advisory), 2=unknown (advisory), 3/other=FAILED (blocking).
    $tcLog = Join-Path $LogDir 'gate-toolchain.log'
    $tcClock = [System.Diagnostics.Stopwatch]::StartNew()
    try {
        $global:LASTEXITCODE = 0
        if ($Overrides.ContainsKey('toolchain')) {
            Invoke-CommandArray -Cmd $Overrides['toolchain'] *>&1 | Out-File -FilePath $tcLog -Encoding utf8
            $tcCode = $LASTEXITCODE
        } else {
            & pwsh -NoProfile -File (Join-Path $RepoRoot 'scripts\toolchain-latest.ps1') *>&1 | Out-File -FilePath $tcLog -Encoding utf8
            $tcCode = $LASTEXITCODE
        }
    }
    catch {
        $_ | Out-String | Out-File -FilePath $tcLog -Encoding utf8
        $tcCode = 3
    }
    $tcClock.Stop()

    $tcBehind = @(Select-String -Path $tcLog -Pattern 'is behind, pinned' -ErrorAction SilentlyContinue |
        ForEach-Object { ($_.Line -replace '^toolchain-latest:\s*', '').Trim() })

    $tcStatus = switch ($tcCode) {
        0       { 'ok' }
        1       { 'behind' }
        2       { 'unknown' }
        default { 'FAILED' }
    }
    $tcDetail = switch ($tcCode) {
        0       { 'all pins current' }
        1       { $tcBehind -join '; ' }
        2       { (@('upstream unreachable; currency not checked, not current') + $tcBehind) -join '; ' }
        default { "toolchain-latest exited $tcCode" }
    }
    $tcFailed = ($tcCode -notin @(0, 1, 2))
    [void]$results.Add([pscustomobject]@{
        Name    = 'toolchain'
        Status  = $tcStatus
        Seconds = [math]::Round($tcClock.Elapsed.TotalSeconds, 1)
        Log     = $tcLog
        Detail  = $tcDetail
        Failed  = $tcFailed
    })

    # Summary table: one line per gate.
    Write-Host ''
    foreach ($r in $results) {
        $colour = if ($r.Failed) { 'Red' }
                  elseif ($r.Status -eq 'skipped' -or $r.Status -eq 'behind') { 'Yellow' }
                  elseif ($r.Status -eq 'unknown') { 'DarkYellow' }
                  else { 'Green' }
        $secs = $r.Seconds.ToString('0.0', [System.Globalization.CultureInfo]::InvariantCulture)
        $line = '  {0,-20} {1,-12} {2,6}s' -f $r.Name, $r.Status, $secs
        if ($r.Detail) { $line += "  $($r.Detail)" }
        Write-Host $line -ForegroundColor $colour
    }

    $failed = @($results | Where-Object { $_.Failed })
    foreach ($r in $failed) {
        Write-Host ''
        Write-Host "  --- $($r.Name): last 25 lines of $(Split-Path $r.Log -Leaf) ---" -ForegroundColor DarkYellow
        Get-Content -LiteralPath $r.Log -Tail 25 -ErrorAction SilentlyContinue |
            ForEach-Object { Write-Host "  $_" -ForegroundColor DarkYellow }
        Write-Host "  --- full log: $($r.Log)" -ForegroundColor DarkYellow
    }

    Write-Host ''
    if ($failed.Count -gt 0) {
        Write-Host "check-all: $($failed.Count) of $($results.Count) gate(s) FAILED" -ForegroundColor Red
        exit 1
    }
    $skipped = @($results | Where-Object { $_.Status -eq 'skipped' })
    if ($skipped.Count -gt 0) {
        $ranCount = $results.Count - $skipped.Count
        Write-Host "check-all: $ranCount gate(s) ok, $($skipped.Count) skipped (-SkipBuild)" -ForegroundColor Yellow
        exit 0
    }
    Write-Host "check-all: $($results.Count) gate(s) ok" -ForegroundColor Green
    exit 0
}
finally {
    Pop-Location
}
