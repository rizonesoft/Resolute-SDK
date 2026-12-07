<#
.SYNOPSIS
    Run every Resolute-SDK gate in one command (MIT-original, D00 T01 s4).

.DESCRIPTION
    Executes the repository's 18 ordered gates from the repository root,
    writes full per-gate logs into a unique per-run scratch directory outside
    the checkout (or -LogDir when provided, validated to stay outside the
    checkout before creation and passed through to child build.ps1 calls),
    writes a structured gate-results.json for ci-gate-summary.ps1, clears
    RESOLUTE_UPDATE_GOLDENS for CTest children so verification runs never
    overwrite tracked goldens, prints one summary line per gate, and prints
    only the last 25 lines plus full log path for failed gates.

.PARAMETER SkipBuild
    Skip build Debug, build Release, tidy ratchet, tests debug, and tests
    release. Skipped gates are reported as 'skipped' with detail '-SkipBuild'
    and are never folded into the 'ok' count.

.PARAMETER LogDir
    Directory for per-gate logs and child build logs. Must resolve outside
    the repository checkout. Defaults to a unique per-run subdirectory under
    R:\scratch\resolute-sdk-gate-logs (when R:\scratch exists) or
    <Temp>\resolute-sdk-gate-logs.

.PARAMETER TidyBase
    Optional git base revision forwarded to scripts/tidy-ratchet.py --base.

.PARAMETER PrintPlanJson
    Print the resolved 18-gate execution plan as JSON and exit 0 without
    running any gate (used by tests to verify exact executables and args).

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
    [switch]$PrintPlanJson,
    [string]$RepoRoot = '',
    [string]$GateOverridesJson = ''
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if ($PSVersionTable.PSVersion -ge [version]'7.3') {
    $PSNativeCommandUseErrorActionPreference = $false
}

function Resolve-PhysicalPath {
    param([string]$Path)
    $full = [IO.Path]::GetFullPath($Path)
    $root = [IO.Path]::GetPathRoot($full)
    $rest = $full.Substring($root.Length)
    $segments = @($rest -split '[\\/]+' | Where-Object { $_ -ne '' })
    $cur = $root.TrimEnd('\') + '\'
    foreach ($seg in $segments) {
        $cur = Join-Path $cur $seg
        $hops = 0
        while ((Test-Path -LiteralPath $cur) -and $hops -lt 16) {
            $item = Get-Item -LiteralPath $cur -Force
            if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0) { break }
            $target = $item.ResolveLinkTarget($true)
            if ($null -eq $target) { break }
            $cur = $target.FullName
            $hops++
        }
    }
    return [IO.Path]::GetFullPath($cur).TrimEnd('\')
}

function Test-InsideRoot {
    param([string]$PhysicalPath, [string]$PhysicalRoot)
    $p = $PhysicalPath.TrimEnd('\')
    $r = $PhysicalRoot.TrimEnd('\')
    if ($p -ieq $r) { return $true }
    return $p.StartsWith($r + '\', [System.StringComparison]::OrdinalIgnoreCase)
}

$CallerCwd = (Get-Location).ProviderPath
if (-not $RepoRoot) {
    $RepoRoot = Split-Path $PSScriptRoot -Parent
}
$RepoRoot = [IO.Path]::GetFullPath($RepoRoot, $CallerCwd).TrimEnd('\')
$PhysicalRepoRoot = Resolve-PhysicalPath $RepoRoot

if (-not $LogDir) {
    $baseLogRoot = if (Test-Path -LiteralPath 'R:\scratch') {
        'R:\scratch\resolute-sdk-gate-logs'
    } else {
        Join-Path ([IO.Path]::GetTempPath()) 'resolute-sdk-gate-logs'
    }
    $runId = "run-$(Get-Date -Format 'yyyyMMdd-HHmmss')-$PID-$([guid]::NewGuid().ToString('N').Substring(0, 8))"
    $LogDir = Join-Path $baseLogRoot $runId
} else {
    $LogDir = [IO.Path]::GetFullPath($LogDir, $CallerCwd)
}

$PhysicalLogDir = Resolve-PhysicalPath $LogDir
if (Test-InsideRoot -PhysicalPath $PhysicalLogDir -PhysicalRoot $PhysicalRepoRoot) {
    Write-Host "check-all: refusing -LogDir inside checkout ($PhysicalLogDir); logs must stay outside $PhysicalRepoRoot" -ForegroundColor Red
    exit 1
}

function Resolve-WorkingPathPython {
    foreach ($name in @('python', 'python3', 'py')) {
        $cmds = @(Get-Command $name -All -ErrorAction SilentlyContinue)
        foreach ($cmd in $cmds) {
            $src = $cmd.Source
            if (-not $src) { continue }
            try {
                & $src -c 'import sys; sys.exit(0)' 2>$null | Out-Null
                if ($LASTEXITCODE -eq 0) {
                    return $src
                }
            } catch {
                continue
            }
        }
    }
    return $null
}

$Ctest = Join-Path $RepoRoot 'reskit\cmake\bin\ctest.exe'
$PinnedPython = Join-Path $RepoRoot 'reskit\python\python.exe'
$PathPython = Resolve-WorkingPathPython
if (Test-Path -LiteralPath $PinnedPython) {
    $StdlibPython = $PinnedPython
} else {
    if (-not $PathPython) {
        throw 'check-all: no Python found (looked in reskit\python\python.exe, then python, python3, py on PATH); run pwsh scripts/bootstrap.ps1'
    }
    $StdlibPython = $PathPython
    if (-not $PrintPlanJson) {
        Write-Host "check-all: reskit\python\python.exe not present, using $StdlibPython from PATH" -ForegroundColor Yellow
    }
}

$TestPython = if ($PathPython) { $PathPython } else { $StdlibPython }

$NodeCmd = Get-Command 'node' -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty Source
$NodeExe = if ($NodeCmd) { $NodeCmd } else { 'node' }

$TidyArgs = @(
    (Join-Path $RepoRoot 'scripts\tidy-ratchet.py'),
    '--log', (Join-Path $LogDir 'gate-tidy.log'),
    '--result-json', (Join-Path $LogDir 'gate-tidy-result.json')
)
if ($TidyBase) {
    $TidyArgs += @('--base', $TidyBase)
}

$GateSpecs = @(
    [ordered]@{
        Name               = 'build Debug'
        LogFile            = 'gate-build-debug.log'
        Exe                = 'pwsh'
        Args               = @('-NoProfile', '-File', (Join-Path $RepoRoot 'scripts\build.ps1'), '-Config', 'Debug', '-LogDir', (Join-Path $LogDir 'build-debug'))
        SkipOnSkipBuild    = $true
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'build Release'
        LogFile            = 'gate-build-release.log'
        Exe                = 'pwsh'
        Args               = @('-NoProfile', '-File', (Join-Path $RepoRoot 'scripts\build.ps1'), '-Config', 'Release', '-LogDir', (Join-Path $LogDir 'build-release'))
        SkipOnSkipBuild    = $true
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'tidy ratchet'
        LogFile            = 'gate-tidy-ratchet.log'
        Exe                = $StdlibPython
        Args               = $TidyArgs
        SkipOnSkipBuild    = $true
        ClearUpdateGoldens = $false
        DetailPattern      = '^tidy-ratchet:\s'
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'ratchet self-test'
        LogFile            = 'gate-ratchet-selftest.log'
        Exe                = $StdlibPython
        Args               = @((Join-Path $RepoRoot 'scripts\tidy-ratchet.py'), '--self-test')
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'tests debug'
        LogFile            = 'gate-tests-debug.log'
        Exe                = $Ctest
        Args               = @('--preset', 'debug', '--output-on-failure')
        SkipOnSkipBuild    = $true
        ClearUpdateGoldens = $true
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'tests release'
        LogFile            = 'gate-tests-release.log'
        Exe                = $Ctest
        Args               = @('--preset', 'release', '--output-on-failure')
        SkipOnSkipBuild    = $true
        ClearUpdateGoldens = $true
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'graph validate'
        LogFile            = 'gate-validate.log'
        Exe                = $StdlibPython
        Args               = @((Join-Path $RepoRoot 'scripts\todo-graph.py'), 'validate')
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'plan --check'
        LogFile            = 'gate-plan.log'
        Exe                = $StdlibPython
        Args               = @((Join-Path $RepoRoot 'scripts\todo-graph.py'), 'plan', '--check')
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'design lint'
        LogFile            = 'gate-design-lint.log'
        Exe                = $StdlibPython
        Args               = @((Join-Path $RepoRoot 'scripts\design-lint.py'))
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'brand assets'
        LogFile            = 'gate-brand-assets.log'
        Exe                = $TestPython
        Args               = @((Join-Path $RepoRoot 'brand\build.py'), '--check')
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'reviewers pin'
        LogFile            = 'gate-reviewers-pin.log'
        Exe                = $StdlibPython
        Args               = @((Join-Path $RepoRoot 'scripts\review_pin.py'), '--check')
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'agent tiers'
        LogFile            = 'gate-agent-tiers.log'
        Exe                = $NodeExe
        Args               = @((Join-Path $RepoRoot 'scripts\verify-agent-tiers.mjs'))
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'profile self-test'
        LogFile            = 'gate-profile-selftest.log'
        Exe                = $StdlibPython
        Args               = @((Join-Path $RepoRoot 'scripts\profile-check.py'), '--self-test')
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'conformance self-test'
        LogFile            = 'gate-conformance-selftest.log'
        Exe                = $StdlibPython
        Args               = @((Join-Path $RepoRoot 'scripts\conformance-check.py'), '--self-test')
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'refdata verify self-test'
        LogFile            = 'gate-refdata-verify-selftest.log'
        Exe                = $StdlibPython
        Args               = @((Join-Path $RepoRoot 'scripts\refdata-verify.py'), '--self-test')
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'refdata embed self-test'
        LogFile            = 'gate-refdata-embed-selftest.log'
        Exe                = $StdlibPython
        Args               = @((Join-Path $RepoRoot 'scripts\refdata-embed.py'), '--self-test')
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'refdata server self-test'
        LogFile            = 'gate-refdata-server-selftest.log'
        Exe                = 'pwsh'
        Args               = @('-NoProfile', '-File', (Join-Path $RepoRoot 'tools\refdata\server.ps1'), '-SelfTest')
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'smoke self-test'
        LogFile            = 'gate-smoke-selftest.log'
        Exe                = $StdlibPython
        Args               = @((Join-Path $RepoRoot 'scripts\smoke-run.py'), '--self-test')
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'elevated-smoke self-test'
        LogFile            = 'gate-elevated-smoke-selftest.log'
        Exe                = 'pwsh'
        Args               = @('-NoProfile', '-File', (Join-Path $RepoRoot 'tools\elevated-smoke.ps1'), '-SelfTest')
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'scripts unit tests'
        LogFile            = 'gate-scripts-unittests.log'
        Exe                = $TestPython
        Args               = @('-m', 'unittest', 'discover', '-s', (Join-Path $RepoRoot 'scripts\tests'))
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'hardening'
        LogFile            = 'gate-hardening.log'
        Exe                = 'pwsh'
        Args               = @('-NoProfile', '-File', (Join-Path $RepoRoot 'scripts\hardening-gate.ps1'), '-RepoRoot', $RepoRoot, '-PythonExe', $StdlibPython)
        SkipOnSkipBuild    = $true
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'asan'
        LogFile            = 'gate-asan.log'
        Exe                = 'pwsh'
        Args               = @('-NoProfile', '-File', (Join-Path $RepoRoot 'scripts\asan-gate.ps1'), '-RepoRoot', $RepoRoot)
        SkipOnSkipBuild    = $true
        ClearUpdateGoldens = $true
        DetailPattern      = ''
        Advisory           = $false
    },
    [ordered]@{
        Name               = 'toolchain'
        LogFile            = 'gate-toolchain.log'
        Exe                = 'pwsh'
        Args               = @('-NoProfile', '-File', (Join-Path $RepoRoot 'scripts\toolchain-latest.ps1'))
        SkipOnSkipBuild    = $false
        ClearUpdateGoldens = $false
        DetailPattern      = ''
        Advisory           = $true
    }
)

if ($PrintPlanJson) {
    $GateSpecs | ConvertTo-Json -Depth 4
    exit 0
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

function Invoke-CommandArray {
    param([string]$Exe, [string[]]$CmdArgs)
    & $Exe @CmdArgs
}

$results = [System.Collections.ArrayList]::new()

$prevOutputEncoding = $OutputEncoding
$prevConsoleEncoding = $null
try {
    $prevConsoleEncoding = [Console]::OutputEncoding
} catch {
    $prevConsoleEncoding = $null
}
$hadPyIoEnc = Test-Path -LiteralPath 'Env:PYTHONIOENCODING'
$prevPyIoEnc = if ($hadPyIoEnc) { $env:PYTHONIOENCODING } else { $null }

Push-Location $RepoRoot
try {
    $utf8NoBom = [System.Text.UTF8Encoding]::new($false)
    $OutputEncoding = $utf8NoBom
    if ($null -ne $prevConsoleEncoding) {
        try { [Console]::OutputEncoding = $utf8NoBom } catch [System.IO.IOException] { $prevConsoleEncoding = $null }
    }
    $env:PYTHONIOENCODING = 'utf-8'
    Write-Host ''
    Write-Host 'check-all: running every gate' -ForegroundColor Cyan
    Write-Host ''

    foreach ($spec in $GateSpecs) {
        $log = Join-Path $LogDir $spec.LogFile
        if ($SkipBuild -and $spec.SkipOnSkipBuild) {
            [void]$results.Add([ordered]@{
                Name    = $spec.Name
                Status  = 'skipped'
                Seconds = 0.0
                LogFile = $spec.LogFile
                Log     = $log
                Detail  = '-SkipBuild'
                Failed  = $false
            })
            continue
        }

        $clock = [System.Diagnostics.Stopwatch]::StartNew()
        $hadUpdateGoldens = Test-Path Env:RESOLUTE_UPDATE_GOLDENS
        $savedUpdateGoldens = if ($hadUpdateGoldens) { $env:RESOLUTE_UPDATE_GOLDENS } else { $null }
        try {
            if ($spec.ClearUpdateGoldens -and $hadUpdateGoldens) {
                Remove-Item Env:RESOLUTE_UPDATE_GOLDENS -ErrorAction SilentlyContinue
            }
            $global:LASTEXITCODE = 0
            if ($Overrides.ContainsKey($spec.Name)) {
                $ovCmd = $Overrides[$spec.Name]
                $ovExe = $ovCmd[0]
                $ovArgs = if ($ovCmd.Length -gt 1) { $ovCmd[1..($ovCmd.Length - 1)] } else { @() }
                Invoke-CommandArray -Exe $ovExe -CmdArgs $ovArgs *>&1 | Out-File -FilePath $log -Encoding utf8
                $code = $LASTEXITCODE
            } else {
                Invoke-CommandArray -Exe $spec.Exe -CmdArgs $spec.Args *>&1 | Out-File -FilePath $log -Encoding utf8
                $code = $LASTEXITCODE
            }
        }
        catch {
            $_ | Out-String | Out-File -FilePath $log -Encoding utf8
            $code = 1
        }
        finally {
            if ($spec.ClearUpdateGoldens -and $hadUpdateGoldens) {
                $env:RESOLUTE_UPDATE_GOLDENS = $savedUpdateGoldens
            }
        }
        $clock.Stop()

        if ($spec.Advisory) {
            $tcBehind = @(Select-String -Path $log -Pattern '^toolchain-latest:\s+.*is behind, pinned' -ErrorAction SilentlyContinue |
                ForEach-Object { ($_.Line -replace '^toolchain-latest:\s*', '').Trim() })
            $tcUnreachable = @(Select-String -Path $log -Pattern '^toolchain-latest:\s+could not reach upstream' -ErrorAction SilentlyContinue)

            if ($code -eq 0) {
                $status = 'ok'; $detail = 'all pins current'; $isFailed = $false
            } elseif ($code -eq 1 -and $tcBehind.Count -gt 0) {
                $status = 'behind'; $detail = ($tcBehind -join '; '); $isFailed = $false
            } elseif ($code -eq 2 -and $tcUnreachable.Count -gt 0) {
                $status = 'unknown'
                $detail = ((@('upstream unreachable; currency not checked, not current') + $tcBehind) -join '; ')
                $isFailed = $false
            } else {
                $status = 'FAILED'
                $detail = "toolchain-latest exited $code without confirmed advisory result"
                $isFailed = $true
            }
        } else {
            $detail = ''
            if ($spec.DetailPattern -and (Test-Path -LiteralPath $log)) {
                $detail = @((Get-Content -LiteralPath $log -ErrorAction SilentlyContinue) |
                    Where-Object { $_ -match $spec.DetailPattern } |
                    ForEach-Object { ($_ -replace '^tidy-ratchet:\s*', '').Trim() }) -join ' | '
            }
            $status = if ($code -eq 0) { 'ok' } else { 'FAILED' }
            $isFailed = ($code -ne 0)
        }

        [void]$results.Add([ordered]@{
            Name    = $spec.Name
            Status  = $status
            Seconds = [math]::Round($clock.Elapsed.TotalSeconds, 1)
            LogFile = $spec.LogFile
            Log     = $log
            Detail  = $detail
            Failed  = $isFailed
        })
    }

    # Persist structured gate results so ci-gate-summary.ps1 never parses untrusted child output for filenames.
    $resultsJsonPath = Join-Path $LogDir 'gate-results.json'
    $results | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $resultsJsonPath -Encoding utf8

    Write-Host ''
    foreach ($r in $results) {
        $colour = if ($r.Failed) { 'Red' }
                  elseif ($r.Status -eq 'skipped' -or $r.Status -eq 'behind') { 'Yellow' }
                  elseif ($r.Status -eq 'unknown') { 'DarkYellow' }
                  else { 'Green' }
        $secs = ([double]$r.Seconds).ToString('0.0', [System.Globalization.CultureInfo]::InvariantCulture)
        $line = '  {0,-20} {1,-12} {2,6}s' -f $r.Name, $r.Status, $secs
        if ($r.Detail) { $line += "  $($r.Detail)" }
        Write-Host $line -ForegroundColor $colour
    }

    $failed = @($results | Where-Object { $_.Failed })
    foreach ($r in $failed) {
        Write-Host ''
        Write-Host "  --- $($r.Name): last 25 lines of $($r.LogFile) ---" -ForegroundColor DarkYellow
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
    $OutputEncoding = $prevOutputEncoding
    if ($null -ne $prevConsoleEncoding) {
        try { [Console]::OutputEncoding = $prevConsoleEncoding } catch [System.IO.IOException] { $null = $_ }
    }
    if ($hadPyIoEnc) {
        $env:PYTHONIOENCODING = $prevPyIoEnc
    } elseif (Test-Path -LiteralPath 'Env:PYTHONIOENCODING') {
        Remove-Item -LiteralPath 'Env:PYTHONIOENCODING'
    }
    Pop-Location
}
