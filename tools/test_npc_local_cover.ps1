[CmdletBinding()]
param(
    [string]$Executable,
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [ValidateRange(1, 600)][int]$TimeoutSeconds = 120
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
$Executable = (Resolve-Path -LiteralPath $Executable).Path
$null = New-Item -ItemType Directory -Force -Path $OutputDirectory
$OutputDirectory = (Resolve-Path -LiteralPath $OutputDirectory).Path
if (Get-ChildItem -LiteralPath $OutputDirectory -Force | Select-Object -First 1) {
    throw "Use an empty output directory: $OutputDirectory"
}

function Set-Field($Object, [string]$Name, $Value) {
    $Object | Add-Member -NotePropertyName $Name -NotePropertyValue $Value -Force
}
function Write-Json([string]$Path, $Value) {
    [IO.File]::WriteAllText($Path, (ConvertTo-Json -InputObject $Value -Depth 100),
        [Text.UTF8Encoding]::new($false))
}
$arena = Get-Content -LiteralPath (Join-Path $project 'CombatTrainingGround.json') -Raw -Encoding UTF8 |
    ConvertFrom-Json
function Copy-Record([scriptblock]$Condition) {
    $found = @($arena.objects | Where-Object $Condition)
    if ($found.Count -ne 1) { throw 'The arena fixture reference is missing or ambiguous.' }
    ConvertTo-Json -InputObject $found[0] -Depth 100 | ConvertFrom-Json
}

$floor = Copy-Record { $_.object_name -eq 'Combat Arena Floor' }
$wall = Copy-Record { $_.object_name -eq 'Central High Wall' }
$defender = Copy-Record { $_.object_name -eq 'Iridian Arena NPC' }
$observer = Copy-Record { $_.object_name -eq 'Sirius Arena NPC' }
$first = Copy-Record { $_.has_npc_cover_point -and $_.entity_id -eq 100 }
$second = ConvertTo-Json -InputObject $first -Depth 100 | ConvertFrom-Json
$weapons = @($arena.objects | Where-Object {
    $_.entity_id -in @($defender.equipped_weapon, $observer.equipped_weapon)
})
if ($weapons.Count -ne 2) { throw 'Expected two equipped weapons.' }

# Both exits are on the same collider. The second wait is only 0.8 m from
# the first, so an ordinary global search excluding 1.5 m cannot choose it.
$floor.position = @{x=0.0; y=2.0; z=0.0}
$floor.scale = @{x=5.5; y=1.0; z=5.5}
$wall.position = @{x=0.0; y=3.9; z=0.0}
$wall.scale = @{x=3.6; y=1.9; z=0.7}
$defender.position = @{x=5.5; y=3.05; z=-1.5}
$defender.rotation = @{x=0.0; y=2.875340604438868; z=0.0}
$observer.position = @{x=4.0; y=3.05; z=4.0}
$observer.rotation = @{x=0.0; y=-0.26625204915092526; z=0.0}
foreach ($actor in @($defender, $observer)) {
    Set-Field $actor 'npc_combat_wander_until_contact' $false
    Set-Field $actor 'npc_patrol_enabled' $false
    Set-Field $actor 'npc_module_perception' $true
    Set-Field $actor 'npc_module_automatic_tactics' $true
    foreach ($module in @('stationary_fire', 'moving_fire', 'search',
        'dynamic_cover', 'incoming_fire_reaction', 'squad_tactics')) {
        Set-Field $actor ("npc_module_" + $module) $false
    }
}
foreach ($module in @('engagement', 'pursuit', 'cover_selection', 'peek_cycle', 'cover_reposition')) {
    Set-Field $defender ("npc_module_" + $module) $true
    Set-Field $observer ("npc_module_" + $module) $false
}
Set-Field $defender 'npc_tactical_selected_style' 3
Set-Field $defender 'npc_tactical_hide_duration' 0.2
Set-Field $defender 'npc_tactical_expose_duration' 0.35
Set-Field $defender 'npc_tactical_minimum_cover_hold' 0.2
Set-Field $observer 'npc_tactical_selected_style' 1
$first.position = @{x=2.5; y=3.05; z=-2.0}
$first.npc_cover_peek_offset = @(2.3, 0.0, 0.0)
$first.object_name = 'QA first local opening'
$second.id = $second.entity_id = 202
$second.position = @{x=1.7; y=3.05; z=-2.0}
$second.npc_cover_peek_offset = @(3.1, 0.0, -1.0)
$second.object_name = 'QA neighboring opening on the same wall'
foreach ($point in @($first, $second)) {
    Set-Field $point 'npc_cover_enabled' $true
    Set-Field $point 'npc_cover_crouched' $false
    Set-Field $point 'npc_cover_allow_opposite_peek' $false
    Set-Field $point 'npc_cover_protection_height' 1.65
}
$arena.objects = @($floor, $wall, $defender, $observer, $first, $second) + $weapons
$scenePath = Join-Path $OutputDirectory 'local-cover-scene.json'
Write-Json $scenePath $arena
$actionsPath = Join-Path $OutputDirectory 'local-cover-actions.json'
Write-Json $actionsPath @(
    @{tick=1; faction='sirius'; actor=0; action='hold'},
    @{tick=1; faction='iridian'; actor=0; action='magazine'; rounds=2}
)
$scenarios = @(@{
    id='same_wall'; scene=$scenePath; iridian=1; sirius=1; ticks=1200; hz=60
    layout='authored'; knowledge='unaware'; profile='authored'; script=$actionsPath
})
$scenarioPath = Join-Path $OutputDirectory 'local-cover-cases.json'
Write-Json $scenarioPath $scenarios
$resultDirectory = Join-Path $OutputDirectory 'runs'
& (Join-Path $project 'scripts/test_npc_battles.ps1') -Executable $Executable `
    -ScenarioFile $scenarioPath -OutputDirectory $resultDirectory -Seed 73 -VerifyReplay `
    -TimeoutSeconds $TimeoutSeconds
$reportPath = Join-Path $resultDirectory 'same_wall-73.json'
$report = Get-Content -LiteralPath $reportPath -Raw -Encoding UTF8 | ConvertFrom-Json
$actor = @($report.actors | Where-Object faction -eq 'iridian')
if ($report.frames -ne 1200 -or $report.dropped_events -ne 0 -or $actor.Count -ne 1 -or
    @($report.script_actions | Where-Object { !$_.accepted }).Count -ne 0) {
    throw 'The local-cover fixture did not complete with full telemetry.'
}
$actor = $actor[0]
$shifts = @($report.events | Where-Object {
    $_.npc -eq $actor.entity -and $_.decision -eq 'cover_local_reposition' -and
    $_.chosen -eq 'shift_along_wall' -and $_.outcome -eq 'local_route_committed'
})
if (!$shifts) { throw 'No protected local shift was exercised after the failed peek cycles.' }
$assignments = @($report.events | Where-Object {
    $_.npc -eq $actor.entity -and $_.kind -eq 'cover_assigned'
})
if ($assignments.Count -lt 2) { throw 'The local shift did not commit a different reservation.' }
$initial = $assignments[0]
$shifted = @($assignments | Where-Object {
    $_.frame -ge $shifts[0].frame -and
    [Math]::Abs($_.position[0] - 1.7) -lt 0.2 -and [Math]::Abs($_.position[2] + 2.0) -lt 0.2
})
if (!$shifted -or [Math]::Abs($initial.position[0] - 2.5) -gt 0.2) {
    throw 'The NPC did not move between the intended two nearby points on the wall.'
}
if ($actor.metrics.shots -ne 0 -or $report.metrics.damage_taken -ne 0) {
    throw 'The no-shot fixture unexpectedly used weapon damage.'
}
$reloads = @($report.events | Where-Object {
    $_.npc -eq $actor.entity -and $_.decision -eq 'protected_reload' -and $_.outcome -eq 'reload_started'
})
if (!$reloads) { throw 'The low magazine never triggered a protected partial reload.' }
$peeks = @($report.events | Where-Object {
    $_.npc -eq $actor.entity -and $_.kind -eq 'peek_started' -and $_.frame -lt $shifts[0].frame
})
if ($peeks.Count -lt 2) { throw 'The shift occurred before the required unsuccessful peek cycles.' }
Write-Json (Join-Path $OutputDirectory 'summary.json') ([ordered]@{
    report=$reportPath; seed=73; replay_verified=$true
    first_assignment=$initial; local_shift=$shifts[0]; nearby_assignment=$shifted[0]
    peeks_before_shift=$peeks.Count; protected_reloads=$reloads.Count
})
Write-Output 'PASS: two unproductive peeks selected a different nearby opening on the same wall.'
Write-Output 'PASS: a low magazine triggered a normal partial reload while protected.'
