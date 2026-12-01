<#
.SYNOPSIS
    Render a Markdown failure summary for GitHub Actions from gate-results.json (MIT-original, D00 T01 s4).

.DESCRIPTION
    Reads the structured gate-results.json written by scripts/check-all.ps1
    inside -LogDir (never parsing untrusted child stdout for filenames),
    validates that every log filename is a plain basename whose resolved path
    stays strictly inside -LogDir, extracts any failing diagnostic blocks
    occurring before the trailing -Lines window (so early failing Catch2 or
    unittest diagnostics are never lost above the tail), and prints the gate
    table plus diagnostics and trailing log lines for each failed gate.

.PARAMETER Output
    Optional path to captured check-all console output.

.PARAMETER LogDir
    Directory containing gate-results.json and per-gate logs.

.PARAMETER Lines
    Number of trailing lines to show per failed gate (default 80).
#>

[CmdletBinding()]
param(
    [string]$Output = '',
    [Parameter(Mandatory)][string]$LogDir,
    [int]$Lines = 80
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Get-EarlyFailureExcerpts {
    param([string[]]$AllLines, [int]$TailLines)
    $cutoff = $AllLines.Count - $TailLines
    if ($cutoff -le 0) {
        return @()
    }
    $excerpts = [System.Collections.ArrayList]::new()
    $i = 0
    while ($i -lt $cutoff -and $excerpts.Count -lt 80) {
        $line = $AllLines[$i]
        if ($line -match '\*\*\*Failed' -or $line -match '^(FAIL|ERROR):\s' -or $line -match ':\d+:\s+FAILED:') {
            $start = [math]::Max(0, $i)
            $end = [math]::Min($cutoff - 1, $i + 24)
            for ($j = $start; $j -le $end; $j++) {
                [void]$excerpts.Add($AllLines[$j])
                if ($AllLines[$j] -match '^assertions:\s+\d+') {
                    $end = $j
                    break
                }
            }
            $i = $end + 1
            continue
        }
        $i++
    }
    return @($excerpts)
}

$fullLogDir = [IO.Path]::GetFullPath($LogDir).TrimEnd('\')
$resultsPath = Join-Path $fullLogDir 'gate-results.json'

if (-not (Test-Path -LiteralPath $resultsPath)) {
    'The run failed before check-all wrote gate-results.json; see the failed workflow step.'
    exit 0
}

$entries = @(Get-Content -LiteralPath $resultsPath -Raw | ConvertFrom-Json)

'### check-all: gate summary'
''
'```'
foreach ($r in $entries) {
    $secs = ([double]$r.Seconds).ToString('0.0', [System.Globalization.CultureInfo]::InvariantCulture)
    $line = '  {0,-20} {1,-12} {2,6}s' -f $r.Name, $r.Status, $secs
    if ($r.Detail) { $line += "  $($r.Detail)" }
    $line
}
'```'

$failed = @($entries | Where-Object { $_.Failed })
foreach ($gate in $failed) {
    ''
    "### Failed gate: $($gate.Name)"
    ''
    $leaf = [string]$gate.LogFile
    if (-not $leaf -or $leaf -match '[\\/]' -or $leaf -eq '.' -or $leaf -eq '..' -or $leaf.Contains('..')) {
        "Refused unsafe log filename ``$leaf``."
        continue
    }
    $candidate = [IO.Path]::GetFullPath((Join-Path $fullLogDir $leaf))
    if (-not $candidate.StartsWith($fullLogDir + '\', [System.StringComparison]::OrdinalIgnoreCase)) {
        "Refused log path outside LogDir: ``$leaf``."
        continue
    }
    if (Test-Path -LiteralPath $candidate) {
        $allLines = @(Get-Content -LiteralPath $candidate)
        $early = @(Get-EarlyFailureExcerpts -AllLines $allLines -TailLines $Lines)
        if ($early.Count -gt 0) {
            "Failing diagnostics above tail in ``$leaf``:"
            ''
            '```'
            $early
            '```'
            ''
        }
        "Last $Lines lines of ``$leaf``:"
        ''
        '```'
        $allLines | Select-Object -Last $Lines
        '```'
    } else {
        "``$leaf`` was not found in ``$fullLogDir``."
    }
}

if (-not $failed) {
    ''
    'No failed gate was recorded in gate-results.json; inspect the failed step log.'
}
