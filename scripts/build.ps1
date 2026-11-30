<#
.SYNOPSIS
    Build the Resolute-SDK static libraries in Debug or Release configuration.

.DESCRIPTION
    One command builds ResoluteUI_static and Lucide_static through the root
    CMakePresets.json presets, validates every pinned reskit/ executable and
    toolchain.json version/stamp before touching any build tree, cleans only
    stale build configurations (and their matching build/deps/<preset>), keeps
    full logs in scratch (never inside the repository), and prints only the
    last 25 lines of tool output plus the full log path on failure.

.PARAMETER Config
    Debug or Release. Defaults to Release.

.PARAMETER ResetMovedTrees
    Remove stale build trees (made for another source directory or naming a
    rooted tool path that no longer exists) along with their matching
    build/deps/<preset> directories, and build nothing.

.PARAMETER RepoRoot
    Override the repository root directory (for isolated tests).

.PARAMETER LogDir
    Override the scratch log directory (defaults to R:\scratch\resolute-sdk-build-logs
    when R:\scratch exists, else <Temp>\resolute-sdk-build-logs).

.EXAMPLE
    pwsh scripts/build.ps1
    pwsh scripts/build.ps1 -Config Debug
    pwsh scripts/build.ps1 -Config Release
#>

[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Config = 'Release',

    [switch]$ResetMovedTrees,

    [string]$RepoRoot = '',

    [string]$LogDir = ''
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if ($PSVersionTable.PSVersion -ge [version]'7.3') {
    $PSNativeCommandUseErrorActionPreference = $false
}

if (-not $RepoRoot) {
    $RepoRoot = Split-Path $PSScriptRoot -Parent
}
$RepoRoot = [IO.Path]::GetFullPath($RepoRoot).TrimEnd('\')

if (-not $LogDir) {
    if (Test-Path -LiteralPath 'R:\scratch' -PathType Container) {
        $LogDir = 'R:\scratch\resolute-sdk-build-logs'
    } else {
        $LogDir = Join-Path ([IO.Path]::GetTempPath()) 'resolute-sdk-build-logs'
    }
}

$ResKitRoot = Join-Path $RepoRoot 'reskit'
$Cmake      = Join-Path $ResKitRoot 'cmake\bin\cmake.exe'
$Ninja      = Join-Path $ResKitRoot 'ninja\ninja.exe'
$Clang      = Join-Path $ResKitRoot 'llvm-mingw\bin\clang.exe'
$Clangxx    = Join-Path $ResKitRoot 'llvm-mingw\bin\clang++.exe'
$Windres    = Join-Path $ResKitRoot 'llvm-mingw\bin\llvm-windres.exe'
$Python     = Join-Path $ResKitRoot 'python\python.exe'
$Sccache    = Join-Path $ResKitRoot 'sccache\sccache.exe'

# ── Strict repository-local toolchain and pin verification ───
# Never falls back to PATH: presets bind ${sourceDir}/reskit/ tools directly,
# and an off-pin reskit/ installation must be caught before cleanup or configure.
function Assert-Toolchain {
    $problems = @()
    $hasVersionMismatch = $false

    $requiredFiles = @(
        'reskit\cmake\bin\cmake.exe',
        'reskit\ninja\ninja.exe',
        'reskit\llvm-mingw\bin\clang.exe',
        'reskit\llvm-mingw\bin\clang++.exe',
        'reskit\llvm-mingw\bin\llvm-windres.exe',
        'reskit\python\python.exe',
        'reskit\sccache\sccache.exe'
    )
    $missingPaths = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
    foreach ($rel in $requiredFiles) {
        $full = Join-Path $RepoRoot $rel
        if (-not (Test-Path -LiteralPath $full -PathType Leaf)) {
            [void]$missingPaths.Add($rel)
            $problems += "missing: $rel (repository copy required; PATH binaries are not accepted)"
        }
    }

    $pinsFile = Join-Path $RepoRoot 'toolchain.json'
    if (-not (Test-Path -LiteralPath $pinsFile -PathType Leaf)) {
        $problems += 'missing: toolchain.json'
    } else {
        $pins = Get-Content -LiteralPath $pinsFile -Raw | ConvertFrom-Json
        foreach ($c in $pins.components) {
            $dir      = Join-Path $ResKitRoot $c.dir
            $relProbe = "reskit\$($c.dir)\$($c.probe -replace '/', '\')"
            $probe    = Join-Path $dir $c.probe

            if (-not (Test-Path -LiteralPath $probe -PathType Leaf)) {
                if (-not $missingPaths.Contains($relProbe)) {
                    [void]$missingPaths.Add($relProbe)
                    $problems += "missing: $relProbe (component $($c.name) wanted $($c.version))"
                }
                continue
            }

            $reported = $null
            try {
                $global:LASTEXITCODE = 0
                $out = & $probe @($c.versionArgs) 2>&1 | Out-String
                if ($LASTEXITCODE -eq 0 -and $out -match $c.versionMatch) { $reported = $Matches[1] }
            } catch {
                $reported = $null
            }

            $pinnedOk = $false
            if ($null -ne $reported) {
                if ($c.reportsOwnVersion) {
                    $pinnedOk = ($reported -eq $c.version)
                } else {
                    $stamp = Join-Path $dir '.pinned-version'
                    $pinnedOk = (Test-Path -LiteralPath $stamp -PathType Leaf) -and
                                ((Get-Content -LiteralPath $stamp -Raw).Trim() -eq $c.version)
                }
            }

            if (-not $pinnedOk) {
                $hasVersionMismatch = $true
                $foundDesc = if ($null -eq $reported) { 'unreadable version' }
                             elseif ($c.reportsOwnVersion) { "found $reported" }
                             else {
                                 $stamp = Join-Path $dir '.pinned-version'
                                 $stampVal = if (Test-Path -LiteralPath $stamp -PathType Leaf) { (Get-Content -LiteralPath $stamp -Raw).Trim() } else { 'missing .pinned-version' }
                                 "binary $reported, stamp $stampVal"
                             }
                $problems += "off-pin: $relProbe ($($c.name): $foundDesc, wanted $($c.version))"
            }
        }
    }

    if ($problems.Count -gt 0) {
        Write-Host 'build: the pinned portable toolchain under reskit/ is not ready' -ForegroundColor Red
        foreach ($p in $problems) {
            Write-Host "  $p" -ForegroundColor Red
        }
        Write-Host '  fix    : pwsh scripts/bootstrap.ps1' -ForegroundColor Yellow
        if ($hasVersionMismatch) {
            Write-Host '  replace: pwsh scripts/bootstrap.ps1 -Replace' -ForegroundColor Yellow
        }
        exit 1
    }
}

# ── Scratch logging with bounded 25-line console excerpt ─────
function Invoke-Logged {
    param([string]$LogName, [scriptblock]$Command)

    New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
    $log = Join-Path $LogDir "$LogName.log"
    $lines = [System.Collections.Generic.List[string]]::new()
    $global:LASTEXITCODE = 0
    & $Command 2>&1 | ForEach-Object {
        $lines.Add([string]$_)
    }
    $code = $LASTEXITCODE
    [IO.File]::WriteAllLines($log, $lines, [Text.UTF8Encoding]::new($false))
    if ($code -ne 0) {
        Write-Host "  --- last 25 lines of $LogName.log ---" -ForegroundColor DarkYellow
        $start = [Math]::Max(0, $lines.Count - 25)
        for ($i = $start; $i -lt $lines.Count; $i++) {
            Write-Host "  $($lines[$i])" -ForegroundColor DarkYellow
        }
        Write-Host "  --- full log: $log" -ForegroundColor DarkYellow
    }
    return $code
}

# ── Per-configuration stale build tree detection and cleanup ─
function Get-MovedBuildTrees {
    $moved = @()
    foreach ($preset in 'debug', 'release') {
        $dir   = Join-Path $RepoRoot "build\$preset"
        $deps  = Join-Path $RepoRoot "build\deps\$preset"
        $cache = Join-Path $dir 'CMakeCache.txt'
        if (-not (Test-Path -LiteralPath $cache -PathType Leaf)) { continue }

        $line = Select-String -LiteralPath $cache -Pattern '^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$' | Select-Object -First 1
        if ($line) {
            $madeRaw = ($line.Matches[0].Groups[1].Value.Trim() -replace '/', '\').TrimEnd('\')
            $madeNorm = try { [IO.Path]::GetFullPath($madeRaw).TrimEnd('\') } catch { $madeRaw }
            if ($madeNorm -ine $RepoRoot) {
                $moved += [pscustomobject]@{ Preset = $preset; Dir = $dir; DepsDir = $deps; MadeFor = $madeRaw }
                continue
            }
        }

        $toolPattern = '^CMAKE_(C_COMPILER|CXX_COMPILER|RC_COMPILER|AR|C_COMPILER_AR|CXX_COMPILER_AR|RANLIB|C_COMPILER_RANLIB|CXX_COMPILER_RANLIB|LINKER|MAKE_PROGRAM|C_COMPILER_LAUNCHER|CXX_COMPILER_LAUNCHER):[A-Z]+=(.+)$'
        $tools = Select-String -LiteralPath $cache -Pattern $toolPattern
        foreach ($tool in $tools) {
            $path = $tool.Matches[0].Groups[2].Value.Trim()
            if ([IO.Path]::IsPathRooted($path) -and -not (Test-Path -LiteralPath $path)) {
                $moved += [pscustomobject]@{ Preset = $preset; Dir = $dir; DepsDir = $deps; MadeFor = "the tool $path, which is gone" }
                break
            }
        }
    }
    return $moved
}

function Reset-MovedBuildTrees {
    $moved = @(Get-MovedBuildTrees)
    if ($moved.Count -eq 0) { return }
    foreach ($m in $moved) {
        Write-Host "build: $($m.Dir) was made for $($m.MadeFor); the tree is stale, so it is removed and rebuilt" -ForegroundColor Yellow
        Remove-Item -LiteralPath $m.Dir -Recurse -Force
        if (Test-Path -LiteralPath $m.DepsDir) {
            Write-Host "build: $($m.DepsDir) is removed with it and fetched again" -ForegroundColor Yellow
            Remove-Item -LiteralPath $m.DepsDir -Recurse -Force
        }
    }
}

# ── Dispatch ─────────────────────────────────────────────────
if ($ResetMovedTrees) {
    Reset-MovedBuildTrees
    exit 0
}

Assert-Toolchain
Reset-MovedBuildTrees

$preset = $Config.ToLowerInvariant()
Write-Host "building Resolute-SDK (2 targets), $Config, x86-64" -ForegroundColor Cyan

$prevSccacheDir = $env:SCCACHE_DIR
$prevSccacheSize = $env:SCCACHE_CACHE_SIZE
Push-Location -LiteralPath $RepoRoot
try {
    # Keep sccache isolated inside this checkout's build/sccache, matching CMakePresets.json.
    $env:SCCACHE_DIR = Join-Path $RepoRoot 'build\sccache'
    $env:SCCACHE_CACHE_SIZE = '10G'

    Write-Host "  configuring Resolute-SDK ($Config)..." -ForegroundColor DarkGray
    $cfgCode = Invoke-Logged "ResoluteSDK-$Config-configure" { & $Cmake --preset $preset }
    if ($cfgCode -ne 0) {
        Write-Host "build: configure failed for Resolute-SDK ($Config)" -ForegroundColor Red
        exit 1
    }

    Write-Host "  compiling Resolute-SDK ($Config)..." -ForegroundColor DarkGray
    $bldCode = Invoke-Logged "ResoluteSDK-$Config-build" { & $Cmake --build --preset $preset }
    if ($bldCode -ne 0) {
        Write-Host "build: compile failed for Resolute-SDK ($Config)" -ForegroundColor Red
        exit 1
    }
}
finally {
    if ($null -eq $prevSccacheDir) {
        if (Test-Path Env:SCCACHE_DIR) { Remove-Item Env:SCCACHE_DIR }
    } else {
        $env:SCCACHE_DIR = $prevSccacheDir
    }
    if ($null -eq $prevSccacheSize) {
        if (Test-Path Env:SCCACHE_CACHE_SIZE) { Remove-Item Env:SCCACHE_CACHE_SIZE }
    } else {
        $env:SCCACHE_CACHE_SIZE = $prevSccacheSize
    }
    Pop-Location
}

$targets = [ordered]@{
    'ResoluteUI_static' = "build\$preset\sdk\resolute-ui\libResoluteUI_static.a"
    'Lucide_static'     = "build\$preset\sdk\lucide\libLucide_static.a"
}

Write-Host ''
$failed = 0
foreach ($name in $targets.Keys) {
    $rel  = $targets[$name]
    $full = Join-Path $RepoRoot $rel
    if ((Test-Path -LiteralPath $full -PathType Leaf) -and ((Get-Item -LiteralPath $full).Length -gt 0)) {
        Write-Host ("  {0,-18} OK      {1}" -f $name, $rel) -ForegroundColor Green
    } else {
        Write-Host ("  {0,-18} FAILED  missing {1}" -f $name, $rel) -ForegroundColor Red
        $failed++
    }
}

Write-Host ''
if ($failed -gt 0) {
    Write-Host "build: $failed of $($targets.Count) target(s) failed ($Config)" -ForegroundColor Red
    exit 1
}

Write-Host "build: $($targets.Count) target(s) built, $Config, output under build\$preset\" -ForegroundColor Green
exit 0
