[CmdletBinding()]
param(
    [string]$Executable,
    [Parameter(Mandatory = $true)][string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
if (!$Executable) {
    $Executable = @(
        (Join-Path $project 'x64/Debug/DX_FrameWork.exe'),
        (Join-Path (Split-Path -Parent $project) 'x64/Debug/DX_FrameWork.exe')
    ) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } |
        ForEach-Object { Get-Item -LiteralPath $_ } |
        Sort-Object LastWriteTimeUtc -Descending |
        Select-Object -First 1 -ExpandProperty FullName
    if (!$Executable) { throw 'Build Debug x64 first or pass -Executable.' }
}

$null = New-Item -ItemType Directory -Force -Path $OutputDirectory
$outputPath = (Resolve-Path -LiteralPath $OutputDirectory).Path
if (Get-ChildItem -LiteralPath $outputPath -Force | Select-Object -First 1) {
    throw "Use an empty output directory: $outputPath"
}
# Copy the authored arena so the wounded fixture changes only its two
# fighters. The published arena is never edited by this regression.
$arenaPath = Join-Path $project 'levels/CombatTrainingGround.json'
$arena = Get-Content -LiteralPath $arenaPath -Raw -Encoding UTF8 | ConvertFrom-Json
$left = @($arena.objects | Where-Object { $_.object_name -eq 'Iridian Arena NPC' })
$right = @($arena.objects | Where-Object { $_.object_name -eq 'Sirius Arena NPC' })
if ($left.Count -ne 1 -or $right.Count -ne 1) { throw 'Expected both authored NPCs.' }
$left[0].npc_health = 35.0
$left[0].npc_max_health = 100.0
$left[0].position = @{x=-4.0; y=3.05; z=-10.0}
$left[0].rotation = @{x=0.0; y=-1.5707963267948966; z=0.0}
$right[0].npc_health = 100.0
$right[0].npc_max_health = 100.0
$right[0].position = @{x=4.0; y=3.05; z=-15.0}
$right[0].rotation = @{x=0.0; y=1.5707963267948966; z=0.0}
$woundedScene = Join-Path $outputPath 'wounded-open.json'
ConvertTo-Json -InputObject $arena -Depth 100 | Set-Content -LiteralPath $woundedScene -Encoding UTF8

$scenarioPath = Join-Path $outputPath 'cover-route-cases.json'
$scenarios = @(
    @{ id='duel'; scene='levels/CombatTrainingGround.json'; iridian=1; sirius=1;
        ticks=900; hz=60; layout='open'; knowledge='unaware'; profile='full' },
    @{ id='team_open'; scene='levels/CombatTrainingGround.json'; iridian=2; sirius=1;
        ticks=1200; hz=60; layout='open'; knowledge='unaware'; profile='full' },
    @{ id='wounded_open'; scene=$woundedScene; iridian=1; sirius=1;
        ticks=480; hz=60; layout='authored'; knowledge='unaware'; profile='full' }
)
ConvertTo-Json -InputObject $scenarios | Set-Content -LiteralPath $scenarioPath -Encoding UTF8
$results = Join-Path $outputPath 'runs'
& (Join-Path $project 'scripts/test_npc_battles.ps1') -Executable $Executable `
    -ScenarioFile $scenarioPath -OutputDirectory $results -Seed 73 -VerifyReplay

function Read-Battle([string]$Case) {
    Get-Content -LiteralPath (Join-Path $results "$Case-73.json") -Raw -Encoding UTF8 |
        ConvertFrom-Json
}

$duel = Read-Battle 'duel'
if ($duel.dropped_events -ne 0 -or
    $null -eq $duel.metrics.cover_near_contact_frames -or
    $duel.metrics.cover_near_contact_frames -ne 0) {
    throw 'The duel has missing telemetry or a cover transfer reached opposing capsule clearance.'
}
if ($duel.metrics.cover_assignments -lt 2) {
    throw 'The duel stopped exercising both cover transfers.'
}
$avoided = @($duel.events | Where-Object {
    $_.decision -eq 'cover_route_safety' -and $_.reason -eq 'Cover route crosses a visible opponent'
})
if (@($avoided.npc | Sort-Object -Unique).Count -ne 2) {
    throw 'The reproducible duel did not exercise the in-flight safety check for both actors.'
}

$team = Read-Battle 'team_open'
if ($team.dropped_events -ne 0 -or $team.metrics.cover_near_contact_frames -ne 0) {
    throw 'The team run lost telemetry or reached opposing capsule clearance.'
}
$health = @{}
$lastHit = @{}
foreach ($actor in $team.actors) {
    $health[[int]$actor.entity] = $actor.initial_health
}
foreach ($event in $team.events) {
    $npc = [int]$event.npc
    if ($event.kind -eq 'damage') {
        $health[$npc] = $event.health
        $lastHit[$npc] = $event.time_seconds
    }
    if ($event.kind -ne 'cover_assigned') { continue }
    if ($null -eq $event.route_length) { throw 'Cover assignment has no Detour length.' }
    # DamageSystem marks the next three seconds as under fire. For this
    # fixture each fighter starts with 100 HP, so 35 HP is the wounded limit.
    if ($health[$npc] -le 35 -and $lastHit.ContainsKey($npc) -and
        $event.time_seconds - $lastHit[$npc] -lt 2.95 -and $event.route_length -gt 8.01) {
        throw "NPC $npc chose a $($event.route_length) m route while wounded and under fire."
    }
}
$wounded = Read-Battle 'wounded_open'
$subject = @($wounded.actors | Where-Object { $_.initial_health -eq 35.0 })
if ($wounded.dropped_events -ne 0 -or $subject.Count -ne 1) {
    throw 'The wounded fixture has missing telemetry or the wrong starting health.'
}
$assignment = @($wounded.events | Where-Object {
    $_.npc -eq $subject[0].entity -and $_.kind -eq 'cover_assigned' -and
    $_.routes_rejected_for_length -gt 0 -and $_.route_length -le 8.01
})
if (!$assignment) { throw 'The wounded NPC must reject a long route and find a shorter one.' }

Write-Output 'PASS: opposing cover transfers were cancelled before capsule clearance.'
Write-Output 'PASS: no wounded actor under fire started a long cover transfer in the 2v1 replay.'
Write-Output 'PASS: the wounded fixture rejected long candidates and accepted a shorter route.'
