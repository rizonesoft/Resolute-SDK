<#
.SYNOPSIS
    Render a Markdown failure summary for GitHub Actions from check-all output (MIT-original, D00 T01 s4).

.PARAMETER Output
    Path to the captured check-all console output file.

.PARAMETER LogDir
    Directory containing the per-gate log files.

.PARAMETER Lines
    Number of trailing lines to show per failed gate (default 80).
#>

[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Output,
    [Parameter(Mandatory)][string]$LogDir,
    [int]$Lines = 80
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if (-not (Test-Path -LiteralPath $Output)) {
    'The run failed before check-all produced output; see the failed workflow step.'
    exit 0
}

$text = @(Get-Content -LiteralPath $Output)
$rows = @($text | Where-Object {
    $_ -match '^\s{2}\S.*?\s(ok|FAILED|skipped|behind|unknown)\s+[0-9.]+s'
})
$failed = @($text | ForEach-Object {
    if ($_ -match '^\s*--- (.+): last \d+ lines of (\S+) ---\s*$') {
        [pscustomobject]@{ Gate = $Matches[1]; Log = $Matches[2] }
    }
})

'### check-all: gate summary'
''
'```'
if ($rows) { $rows } else { 'check-all stopped before printing the gate table.' }
'```'

foreach ($gate in $failed) {
    ''
    "### Failed gate: $($gate.Gate)"
    ''
    $logPath = Join-Path $LogDir $gate.Log
    if (Test-Path -LiteralPath $logPath) {
        "Last $Lines lines of ``$($gate.Log)``:"
        ''
        '```'
        Get-Content -LiteralPath $logPath -Tail $Lines
        '```'
    } else {
        "``$($gate.Log)`` was not found in ``$LogDir``."
    }
}

if (-not $failed) {
    ''
    'No failed gate was named by check-all; inspect the failed step log.'
}
