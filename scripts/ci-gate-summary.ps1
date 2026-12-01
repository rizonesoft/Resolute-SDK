<#
.SYNOPSIS
    Render a Markdown failure summary for GitHub Actions from gate-results.json (MIT-original, D00 T01 s4).

.DESCRIPTION
    Reads the structured gate-results.json written by scripts/check-all.ps1
    inside -LogDir (never parsing untrusted child stdout for filenames),
    validates that every log filename is a plain basename whose resolved path
    stays strictly inside -LogDir, and prints the gate table plus the last
    -Lines lines of each failed gate's log.

.PARAMETER Output
    Optional path to captured check-all console output (used only as fallback
    status message when gate-results.json was not written).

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
        "Last $Lines lines of ``$leaf``:"
        ''
        '```'
        Get-Content -LiteralPath $candidate -Tail $Lines
        '```'
    } else {
        "``$leaf`` was not found in ``$fullLogDir``."
    }
}

if (-not $failed) {
    ''
    'No failed gate was recorded in gate-results.json; inspect the failed step log.'
}
