param(
    [string]$Executable = "$PSScriptRoot\..\..\x64\Debug\DX_FrameWork.exe",
    [string]$OutputDirectory = (Join-Path ([IO.Path]::GetTempPath()) ("foyege-fall-" + [guid]::NewGuid()))
)
$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
$null = New-Item -ItemType Directory -Force -Path $OutputDirectory
$OutputDirectory = (Resolve-Path -LiteralPath $OutputDirectory).Path
$actions = Join-Path $OutputDirectory 'fall-actions.json'
$report = Join-Path $OutputDirectory 'fall-report.json'
@(
    @{tick=1; faction='iridian'; actor=0; action='hold'}
    @{tick=1; faction='sirius'; actor=0; action='hold'}
    @{tick=18; faction='iridian'; actor=0; action='damage'; amount=500}
) | ConvertTo-Json | Set-Content -LiteralPath $actions -Encoding utf8NoBOM
$arguments = @('--npc-qa','--ticks','258','--hz','60','--seed','73',
    '--layout','authored','--scene','levels/CombatTrainingGround.json',
    '--script', ('"' + $actions + '"'), '--report', ('"' + $report + '"'))
$proc = Start-Process -FilePath $Executable -WorkingDirectory $project -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardError (Join-Path $OutputDirectory 'errors.txt')
if (!$proc.WaitForExit(60000)) {
    $proc.Kill()
    throw "Timeout. Logs in $OutputDirectory"
}
if ($proc.ExitCode -ne 0) { throw "Engine failed. Logs in $OutputDirectory" }
$result = Get-Content -LiteralPath $report -Raw | ConvertFrom-Json
$id = ($result.script_actions | Where-Object action -eq 'damage').entity
$subject = $result.actors | Where-Object entity -eq $id
$body = $subject.ragdoll
if (!$subject -or $subject.alive -or !$body -or $null -eq $body.head_y -or
    $body.min_y -lt 2.85 -or $body.min_y -gt 3.2 -or $body.max_y -gt 4.0 -or
    $body.head_y -lt 2.97 -or $body.head_y -gt 3.85) {
    throw "Expected a fallen Kevin on the arena floor. See $report"
}
"PASS Kevin on floor, head Y = $($body.head_y), bounds = $($body.min_y)..$($body.max_y)"
