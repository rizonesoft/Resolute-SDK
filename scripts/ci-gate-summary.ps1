<#
.SYNOPSIS
    Render a Markdown failure summary for GitHub Actions from gate-results.json (MIT-original, D00 T01 s4).

.DESCRIPTION
    Reads the structured gate-results.json written by scripts/check-all.ps1
    inside -LogDir (never parsing untrusted child stdout for filenames),
    validates that every log filename is a plain basename whose resolved path
    stays strictly inside -LogDir, and streams each failed gate's log in
    bounded O(1) memory to capture up to 80 lines of early failing diagnostic
    blocks (above the tail) plus the final -Lines lines.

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

function Read-BoundedFailureLog {
    param([string]$Path, [int]$TailLimit, [int]$EarlyBudget = 80)

    $tail = [System.Collections.Generic.Queue[string]]::new()
    $early = [System.Collections.ArrayList]::new()
    $capturing = 0
    $lineNo = 0

    $reader = [System.IO.StreamReader]::new($Path, [System.Text.Encoding]::UTF8, $true)
    try {
        while ($null -ne ($line = $reader.ReadLine())) {
            $lineNo++
            if ($TailLimit -gt 0) {
                $tail.Enqueue($line)
                if ($tail.Count -gt $TailLimit) {
                    [void]$tail.Dequeue()
                }
            }
            if ($early.Count -lt $EarlyBudget) {
                if ($capturing -eq 0 -and (
                    $line -match '\*\*\*Failed' -or
                    $line -match '^(FAIL|ERROR):\s' -or
                    $line -match ':\d+:\s+FAILED:'
                )) {
                    $capturing = 25
                }
                if ($capturing -gt 0) {
                    [void]$early.Add([pscustomobject]@{ LineNo = $lineNo; Text = $line })
                    $capturing--
                    if ($line -match '^assertions:\s+\d+') {
                        $capturing = 0
                    }
                }
            }
        }
    }
    finally {
        $reader.Dispose()
    }

    $tailStartLine = [math]::Max(1, $lineNo - $tail.Count + 1)
    $aboveTail = @($early | Where-Object { $_.LineNo -lt $tailStartLine } | ForEach-Object { $_.Text })
    return [pscustomobject]@{
        Early = $aboveTail
        Tail  = @($tail.ToArray())
    }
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
        $parsed = Read-BoundedFailureLog -Path $candidate -TailLimit $Lines
        if ($parsed.Early.Count -gt 0) {
            "Failing diagnostics above tail in ``$leaf`` (bounded excerpt):"
            ''
            '```'
            $parsed.Early
            '```'
            ''
        }
        "Last $Lines lines of ``$leaf``:"
        ''
        '```'
        $parsed.Tail
        '```'
    } else {
        "``$leaf`` was not found in ``$fullLogDir``."
    }
}

if (-not $failed) {
    ''
    'No failed gate was recorded in gate-results.json; inspect the failed step log.'
}
