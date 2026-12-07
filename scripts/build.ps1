<#
.SYNOPSIS
    Build the Resolute-SDK static libraries in Debug or Release configuration.

.DESCRIPTION
    One command builds ResoluteUI_static and Lucide_static through the root
    CMakePresets.json presets, validates toolchain.json and every pinned
    reskit/ executable (including companion binaries and stamps) before
    touching any build tree, removes only stale build configurations and their
    matching build/deps/<preset> after verifying deletion paths stay inside
    the checkout, streams full logs into a unique per-run scratch directory
    (never inside the repository), and prints only the last 25 lines of tool
    output plus the full log path on failure.

.PARAMETER Config
    Debug or Release. Defaults to Release.

.PARAMETER ResetMovedTrees
    Validate the pinned toolchain, then remove stale build trees (made for
    another source directory or naming a rooted tool path that no longer
    exists) along with their matching build/deps/<preset> directories, and
    build nothing.

.PARAMETER RepoRoot
    Override the repository root directory (for isolated tests).

.PARAMETER LogDir
    Override the scratch log root directory (defaults to
    R:\scratch\resolute-sdk-build-logs when R:\scratch exists, else
    <Temp>\resolute-sdk-build-logs). Must resolve outside the checkout.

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

$CallerCwd = (Get-Location).ProviderPath
if (-not $RepoRoot) {
    $RepoRoot = Split-Path $PSScriptRoot -Parent
}
$RepoRoot = [IO.Path]::GetFullPath($RepoRoot, $CallerCwd).TrimEnd('\')

# ── Physical path resolution and containment checks ──────────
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
            if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0) {
                break
            }
            $target = $item.ResolveLinkTarget($true)
            if ($null -eq $target) {
                break
            }
            $cur = $target.FullName
            $hops++
        }
    }
    return [IO.Path]::GetFullPath($cur).TrimEnd('\')
}

function Test-IsInsideRoot {
    param([string]$PhysicalPath, [string]$PhysicalRoot)

    $normPath = $PhysicalPath.TrimEnd('\')
    $normRoot = $PhysicalRoot.TrimEnd('\')
    if ($normPath -ieq $normRoot) { return $true }
    return $normPath.StartsWith($normRoot + '\', [System.StringComparison]::OrdinalIgnoreCase)
}

function Assert-SafeRemovalPath {
    param([string]$RelativeSubPath, [string]$AllowedPhysicalRoot)

    $segments = @($RelativeSubPath -split '[\\/]+' | Where-Object { $_ -ne '' })
    $cur = $RepoRoot
    foreach ($seg in $segments) {
        $cur = Join-Path $cur $seg
        if (-not (Test-Path -LiteralPath $cur)) {
            return
        }
        $item = Get-Item -LiteralPath $cur -Force
        if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
            Write-Host "build: refusing to delete under reparse point $cur (destination must stay strictly at $RelativeSubPath inside the checkout)" -ForegroundColor Red
            exit 1
        }
    }

    $phys = Resolve-PhysicalPath $cur
    $expectedPhys = [IO.Path]::GetFullPath((Join-Path $AllowedPhysicalRoot $RelativeSubPath)).TrimEnd('\')
    if ($phys -ine $expectedPhys) {
        Write-Host "build: refusing to delete $cur because its physical destination ($phys) does not match expected checkout path ($expectedPhys)" -ForegroundColor Red
        exit 1
    }
}

$RepoPhysicalRoot = Resolve-PhysicalPath $RepoRoot

# Resolve -LogDir against the caller's working directory before any Push-Location,
# and refuse any path (direct, relative, or junctioned) that lands inside the checkout.
if ($LogDir) {
    $LogRoot = [IO.Path]::GetFullPath($LogDir, $CallerCwd).TrimEnd('\')
} elseif (Test-Path -LiteralPath 'R:\scratch' -PathType Container) {
    $LogRoot = 'R:\scratch\resolute-sdk-build-logs'
} else {
    $LogRoot = Join-Path ([IO.Path]::GetTempPath()) 'resolute-sdk-build-logs'
}
$LogPhysicalRoot = Resolve-PhysicalPath $LogRoot
if (Test-IsInsideRoot -PhysicalPath $LogPhysicalRoot -PhysicalRoot $RepoPhysicalRoot) {
    Write-Host "build: refusing -LogDir '$LogDir' because its resolved path ($LogPhysicalRoot) is inside the checkout ($RepoPhysicalRoot); full logs must live in scratch" -ForegroundColor Red
    exit 1
}

$RunId     = "{0}-{1}-{2}" -f ([DateTime]::UtcNow.ToString('yyyyMMdd-HHmmssfff')), $PID, ([Guid]::NewGuid().ToString('N').Substring(0, 8))
$RunLogDir = Join-Path $LogRoot $RunId

$ResKitRoot = Join-Path $RepoRoot 'reskit'

# Single authoritative map of every toolchain component and repository-local tool the presets require.
$ExpectedComponents = [ordered]@{
    'cmake'      = @{ Dir = 'cmake';      Probe = 'bin\cmake.exe';  Companions = @() }
    'ninja'      = @{ Dir = 'ninja';      Probe = 'ninja.exe';      Companions = @() }
    'llvm-mingw' = @{ Dir = 'llvm-mingw'; Probe = 'bin\clang.exe';  Companions = @('bin\clang++.exe', 'bin\llvm-windres.exe') }
    'python'     = @{ Dir = 'python';     Probe = 'python.exe';     Companions = @() }
    'sccache'    = @{ Dir = 'sccache';    Probe = 'sccache.exe';    Companions = @() }
}
$Cmake = Join-Path $ResKitRoot (Join-Path $ExpectedComponents['cmake'].Dir $ExpectedComponents['cmake'].Probe)

# ── Strict repository-local toolchain and pin verification ───
# Never falls back to PATH: presets bind ${sourceDir}/reskit/ tools directly,
# and an incomplete manifest, partial install, or off-pin reskit/ installation
# must be caught before cleanup or configure.
function Assert-Toolchain {
    $problems = @()
    $needsReplace = $false

    $missingPaths = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
    foreach ($compName in $ExpectedComponents.Keys) {
        $spec = $ExpectedComponents[$compName]
        $compDir = Join-Path $ResKitRoot $spec.Dir
        $compDirExists = Test-Path -LiteralPath $compDir -PathType Container
        $relFiles = @($spec.Probe) + @($spec.Companions)
        foreach ($relInComp in $relFiles) {
            $rel = "reskit\$($spec.Dir)\$relInComp"
            $full = Join-Path $RepoRoot $rel
            if (-not (Test-Path -LiteralPath $full -PathType Leaf)) {
                [void]$missingPaths.Add($rel)
                if ($compDirExists) {
                    $needsReplace = $true
                }
                $problems += "missing: $rel (repository copy required; PATH binaries are not accepted)"
            }
        }
    }

    $pinsFile = Join-Path $RepoRoot 'toolchain.json'
    $pins = $null
    if (-not (Test-Path -LiteralPath $pinsFile -PathType Leaf)) {
        $problems += 'missing: toolchain.json'
    } else {
        try {
            $rawManifest = [IO.File]::ReadAllText($pinsFile)
            if ([string]::IsNullOrWhiteSpace($rawManifest)) {
                $problems += 'invalid: toolchain.json is empty'
            } else {
                $doc = [System.Text.Json.JsonDocument]::Parse($rawManifest)
                try {
                    $rootKind = $doc.RootElement.ValueKind
                } finally {
                    $doc.Dispose()
                }
                if ($rootKind -ne [System.Text.Json.JsonValueKind]::Object) {
                    $problems += "invalid: toolchain.json must be a JSON object (found $rootKind)"
                } else {
                    $pins = $rawManifest | ConvertFrom-Json -NoEnumerate
                }
            }
        } catch {
            $problems += "invalid: toolchain.json is not valid JSON ($($_.Exception.Message))"
        }
    }

    if ($null -ne $pins) {
        $components = @()
        if ($null -ne $pins.PSObject.Properties['components'] -and $pins.components) {
            $components = @($pins.components)
        }
        if ($components.Count -eq 0) {
            $problems += "invalid: toolchain.json has no 'components' entries"
        } else {
            $requiredFields = @('name', 'version', 'dir', 'probe', 'versionArgs', 'versionMatch', 'reportsOwnVersion')
            $byName = [ordered]@{}
            $resKitFull = [IO.Path]::GetFullPath($ResKitRoot).TrimEnd('\')

            foreach ($c in $components) {
                $missingField = $false
                foreach ($f in $requiredFields) {
                    if ($null -eq $c.PSObject.Properties[$f]) {
                        $label = if ($null -ne $c.PSObject.Properties['name'] -and $c.name) { [string]$c.name } else { '<unnamed>' }
                        $problems += "invalid: toolchain.json component '$label' is missing required field '$f'"
                        $missingField = $true
                    }
                }
                if ($missingField) { continue }

                $nameKey = [string]$c.name
                if ($byName.Contains($nameKey)) {
                    $problems += "invalid: toolchain.json lists component '$nameKey' more than once"
                    continue
                }
                $byName[$nameKey] = $c
            }

            foreach ($expectedName in $ExpectedComponents.Keys) {
                if (-not $byName.Contains($expectedName)) {
                    $problems += "invalid: toolchain.json is missing required component '$expectedName'"
                }
            }

            foreach ($compName in $byName.Keys) {
                $c = $byName[$compName]
                $manifestDir = ([string]$c.dir -replace '/', '\').Trim('\')
                $manifestProbe = ([string]$c.probe -replace '/', '\').Trim('\')
                $dirFull = [IO.Path]::GetFullPath((Join-Path $resKitFull $manifestDir)).TrimEnd('\')
                $probeFull = [IO.Path]::GetFullPath((Join-Path $dirFull $manifestProbe))
                if (-not $dirFull.StartsWith($resKitFull + '\', [System.StringComparison]::OrdinalIgnoreCase) -or
                    -not $probeFull.StartsWith($dirFull + '\', [System.StringComparison]::OrdinalIgnoreCase)) {
                    $problems += "invalid: toolchain.json component '$compName' points outside reskit/ ($($c.dir)/$($c.probe))"
                    continue
                }
                if ($ExpectedComponents.Contains($compName)) {
                    $spec = $ExpectedComponents[$compName]
                    if ($manifestDir -ine $spec.Dir -or $manifestProbe -ine $spec.Probe) {
                        $problems += "invalid: toolchain.json component '$compName' probe ($manifestDir\$manifestProbe) does not match expected ($($spec.Dir)\$($spec.Probe))"
                        continue
                    }
                }

                $compDirExists = Test-Path -LiteralPath $dirFull -PathType Container
                $relProbe = "reskit\$manifestDir\$manifestProbe"
                if (-not (Test-Path -LiteralPath $probeFull -PathType Leaf)) {
                    if (-not $missingPaths.Contains($relProbe)) {
                        [void]$missingPaths.Add($relProbe)
                        if ($compDirExists) { $needsReplace = $true }
                        $problems += "missing: $relProbe (component $compName wanted $($c.version))"
                    }
                    continue
                }

                if ($null -ne $c.PSObject.Properties['companions'] -and $c.companions) {
                    foreach ($compRelRaw in @($c.companions)) {
                        $compRel = ([string]$compRelRaw -replace '/', '\').Trim('\')
                        $compFull = [IO.Path]::GetFullPath((Join-Path $dirFull $compRel))
                        $relFull = "reskit\$manifestDir\$compRel"
                        if (-not $compFull.StartsWith($dirFull + '\', [System.StringComparison]::OrdinalIgnoreCase)) {
                            $problems += "invalid: toolchain.json component '$compName' companion points outside reskit/ ($compRelRaw)"
                            continue
                        }
                        if (-not (Test-Path -LiteralPath $compFull -PathType Leaf) -and -not $missingPaths.Contains($relFull)) {
                            [void]$missingPaths.Add($relFull)
                            if ($compDirExists) { $needsReplace = $true }
                            $problems += "missing: $relFull (component $compName companion required)"
                        }
                    }
                }

                $reported = $null
                try {
                    $global:LASTEXITCODE = 0
                    $out = & $probeFull @($c.versionArgs) 2>&1 | Out-String
                    if ($LASTEXITCODE -eq 0 -and $out -match $c.versionMatch) { $reported = $Matches[1] }
                } catch {
                    $reported = $null
                }

                $pinnedOk = $false
                $stampDesc = $null
                if ($null -ne $reported) {
                    if ($c.reportsOwnVersion) {
                        $pinnedOk = ($reported -eq $c.version)
                    } else {
                        $stamp = Join-Path $dirFull '.pinned-version'
                        if (-not (Test-Path -LiteralPath $stamp -PathType Leaf)) {
                            $stampDesc = 'missing .pinned-version'
                        } else {
                            try {
                                $stampVal = [IO.File]::ReadAllText($stamp).Trim()
                                if (-not $stampVal) {
                                    $stampDesc = 'empty .pinned-version'
                                } else {
                                    $stampDesc = $stampVal
                                    $pinnedOk = ($stampVal -eq $c.version)
                                }
                            } catch {
                                $stampDesc = "unreadable .pinned-version ($($_.Exception.Message))"
                            }
                        }
                    }
                }

                if (-not $pinnedOk) {
                    $needsReplace = $true
                    $foundDesc = if ($null -eq $reported) { 'unreadable version' }
                                 elseif ($c.reportsOwnVersion) { "found $reported" }
                                 else { "binary $reported, stamp $stampDesc" }
                    $problems += "off-pin: $relProbe ($compName`: $foundDesc, wanted $($c.version))"
                }
            }
        }
    }

    if ($problems.Count -gt 0) {
        Write-Host 'build: the pinned portable toolchain under reskit/ is not ready' -ForegroundColor Red
        foreach ($p in $problems) {
            Write-Host "  $p" -ForegroundColor Red
        }
        Write-Host '  fix    : pwsh scripts/bootstrap.ps1' -ForegroundColor Yellow
        if ($needsReplace) {
            Write-Host '  replace: pwsh scripts/bootstrap.ps1 -Replace' -ForegroundColor Yellow
        }
        exit 1
    }
}

# ── Streaming scratch logging with bounded 25-line excerpt ───
function Invoke-Logged {
    param([string]$LogName, [scriptblock]$Command)

    New-Item -ItemType Directory -Force -Path $RunLogDir | Out-Null
    $log = Join-Path $RunLogDir "$LogName.log"
    $tail = [System.Collections.Generic.Queue[string]]::new(26)
    $writer = [System.IO.StreamWriter]::new($log, $false, [Text.UTF8Encoding]::new($false))
    $writer.AutoFlush = $true
    $code = 1
    try {
        $global:LASTEXITCODE = 0
        & $Command 2>&1 | ForEach-Object {
            $text = [string]$_
            $writer.WriteLine($text)
            if ($tail.Count -ge 25) {
                [void]$tail.Dequeue()
            }
            $tail.Enqueue($text)
        }
        $code = $LASTEXITCODE
    }
    finally {
        $writer.Dispose()
    }

    if ($code -ne 0) {
        Write-Host "  --- last 25 lines of $LogName.log ---" -ForegroundColor DarkYellow
        foreach ($line in $tail) {
            Write-Host "  $line" -ForegroundColor DarkYellow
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

    # Validate every deletion destination stays strictly at its intended checkout path (no reparse points).
    foreach ($m in $moved) {
        Assert-SafeRemovalPath -RelativeSubPath "build\deps\$($m.Preset)" -AllowedPhysicalRoot $RepoPhysicalRoot
        Assert-SafeRemovalPath -RelativeSubPath "build\$($m.Preset)" -AllowedPhysicalRoot $RepoPhysicalRoot
    }

    # Remove dependencies BEFORE the configuration tree so CMakeCache.txt stays on disk as the
    # staleness witness if dependency deletion is interrupted or blocked by a locked file.
    # Emit each removal line only after Remove-Item succeeds.
    foreach ($m in $moved) {
        if (Test-Path -LiteralPath $m.DepsDir) {
            Remove-Item -LiteralPath $m.DepsDir -Recurse -Force
            Write-Host "build: $($m.DepsDir) removed with stale $($m.Dir)" -ForegroundColor Yellow
        }
        Remove-Item -LiteralPath $m.Dir -Recurse -Force
        Write-Host "build: $($m.Dir) is stale (made for $($m.MadeFor)); removed" -ForegroundColor Yellow
    }
}

# ── Dispatch ─────────────────────────────────────────────────
Assert-Toolchain

if ($ResetMovedTrees) {
    Reset-MovedBuildTrees
    exit 0
}

Reset-MovedBuildTrees

$preset = $Config.ToLowerInvariant()
$targets = [ordered]@{
    'ResoluteUI_static' = "build\$preset\sdk\resolute-ui\libResoluteUI_static.a"
    'Lucide_static'     = "build\$preset\sdk\lucide\libLucide_static.a"
}
if (Test-Path -LiteralPath (Join-Path $RepoRoot 'framework\CMakeLists.txt') -PathType Leaf) {
    $targets['ResoluteFramework_static'] = "build\$preset\sdk\framework\libResoluteFramework_static.a"
}
Write-Host "building Resolute-SDK ($($targets.Count) targets), $Config, x86-64" -ForegroundColor Cyan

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

Write-Host ''
$failed = 0
foreach ($name in $targets.Keys) {
    $rel  = $targets[$name]
    $full = Join-Path $RepoRoot $rel
    if ((Test-Path -LiteralPath $full -PathType Leaf) -and ((Get-Item -LiteralPath $full).Length -gt 0)) {
        Write-Host ("  {0,-24} OK      {1}" -f $name, $rel) -ForegroundColor Green
    } else {
        Write-Host ("  {0,-24} FAILED  missing {1}" -f $name, $rel) -ForegroundColor Red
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
