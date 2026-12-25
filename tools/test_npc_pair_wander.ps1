[CmdletBinding()]
param(
    [string]$Executable,
    [Parameter(Mandatory = $true)][string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
if (!$Executable) { $Executable = Join-Path (Split-Path -Parent $project) 'x64/Debug/DX_FrameWork.exe' }
$null = New-Item -ItemType Directory -Force -Path $OutputDirectory
$OutputDirectory = (Resolve-Path -LiteralPath $OutputDirectory).Path
if (Get-ChildItem -LiteralPath $OutputDirectory -Force | Select-Object -First 1) {
    throw "Use an empty output directory: $OutputDirectory"
}
function Write-Json([string]$Path, $Value) {
    [IO.File]::WriteAllText($Path, (ConvertTo-Json -InputObject $Value -Depth 100 -Compress),
        [Text.UTF8Encoding]::new($false))
}
function Copy-Record($Value) { $Value | ConvertTo-Json -Depth 100 | ConvertFrom-Json }
function Check([bool]$Condition, [string]$Message) { if (!$Condition) { throw "$Message ($OutputDirectory)" } }

# Keep the same arena floor, actor capsules and equipped weapons for every case.
# Both opponents receive a normal Stop command. Neither can grant its observers a target.
$template = Join-Path $OutputDirectory 'template.json'
& (Join-Path $project 'scripts/build_npc_cover_fixture.ps1') -Scene (Join-Path $project 'levels/CombatTrainingGround.json') -Output $template
$base = Get-Content -LiteralPath $template -Raw -Encoding UTF8 | ConvertFrom-Json
$base.objects = @($base.objects | Where-Object { $_.has_npc_combat -or $_.has_weapon -or $_.object_name -eq 'Combat Arena Floor' })
$foe = $base.objects | Where-Object { $_.has_npc_combat -and $_.faction_id -eq 1 }
$second = Copy-Record $foe
$rifle = Copy-Record ($base.objects | Where-Object entity_id -eq $foe.equipped_weapon)
$second.id = $second.entity_id = 375
$rifle.id = $rifle.entity_id = 376
$rifle.weapon_owner = $second.entity_id
$second.inventory_slots[0] = $second.equipped_weapon = $rifle.entity_id
$second.object_name = 'QA stationary observer'
$base.objects += @($second, $rifle)
$cases = foreach ($name in @('paired', 'off', 'one_enabled', 'manual')) {
    $scene = Copy-Record $base
    $actors = @($scene.objects | Where-Object has_npc_combat | Sort-Object faction_id,entity_id)
    Check ($actors.Count -eq 4) 'Template is missing a 2v2 team'
    for ($i = 0; $i -lt $actors.Count; ++$i) {
        $actor = $actors[$i]
        $actor.position = @{x=($(if ($i % 2 -eq 0) {-7.0} else {7.0})); y=3.05; z=($(if ($i -lt 2) {-6.0} else {6.0}))}
        $actor.npc_combat_wander_until_contact = $true
        $actor.npc_patrol_enabled = $false
        $actor.npc_combat_contact_wander_radius = 8.0
        $actor.npc_module_perception = $true
        $actor.npc_combat_see_range = 1.0
        $actor.npc_combat_close_awareness_range = 0.0
        $actor.npc_module_squad_tactics = $true
        $actor.npc_squad_id = 1
        $enablePair = $name -eq 'paired' -or $name -eq 'manual' -or ($name -eq 'one_enabled' -and $i -eq 0)
        $actor | Add-Member -Force -NotePropertyName npc_module_pair_wander -NotePropertyValue $enablePair
    }
    $scenePath = Join-Path $OutputDirectory "$name-scene.json"
    Write-Json $scenePath $scene
    $hold = @(@{tick=1; faction='sirius'; actor=0; action='hold'}, @{tick=1; faction='sirius'; actor=1; action='hold'})
    if ($name -eq 'manual') { $hold += @{tick=1; faction='iridian'; actor=0; action='hold'} }
    $script = Join-Path $OutputDirectory "$name-actions.json"
    Write-Json $script $hold
    @{id=$name; scene=$scenePath; iridian=2; sirius=2; ticks=180; hz=60; layout='authored';
        knowledge='unaware'; profile='authored'; script=$script}
}
$casePath = Join-Path $OutputDirectory 'scenarios.json'
Write-Json $casePath $cases
$runs = Join-Path $OutputDirectory 'runs'
& (Join-Path $project 'scripts/test_npc_battles.ps1') -Executable $Executable -ScenarioFile $casePath -OutputDirectory $runs -Seed 73 -VerifyReplay
$summary = [ordered]@{seed=73; replay_verified=$true; start_gap_m=14.0; cases=[ordered]@{}}
foreach ($case in $cases) {
    $r = Get-Content -LiteralPath (Join-Path $runs "$($case.id)-73.json") -Raw -Encoding UTF8 | ConvertFrom-Json
    $team = @($r.actors | Where-Object faction -eq 'iridian' | Sort-Object entity)
    $changes = @($r.events | Where-Object { $_.decision -eq 'squad_wander' -and $_.outcome -eq 'waypoint_committed' })
    $dx = $team[0].final_position[0] - $team[1].final_position[0]
    $dz = $team[0].final_position[2] - $team[1].final_position[2]
    $gap = [Math]::Sqrt($dx*$dx + $dz*$dz)
    Check ($r.frames -eq 180 -and $r.dropped_events -eq 0 -and $r.metrics.contact_acquisitions -eq 0) "Unexpected contact or incomplete report in $($case.id)"
    Check (@($r.script_actions | Where-Object { !$_.accepted }).Count -eq 0) 'Scripted hold was rejected'
    if ($case.id -eq 'paired') {
        Check (@($changes | Group-Object npc).Count -eq 2 -and @($changes | Where-Object { $_.npc -notin $team.entity }).Count -eq 0) 'Both free allies must commit their own reachable pair waypoints'
        Check ($gap -lt 9.0 -and $team[0].metrics.distance_travelled -gt 1.0 -and $team[1].metrics.distance_travelled -gt 1.0) 'Separated actors did not actually approach one another'
    } else {
        Check ($changes.Count -eq 0) "Paired wander leaked into $($case.id)"
    }
    $summary.cases[$case.id] = [ordered]@{end_gap_m=$gap; waypoint_decisions=$changes.Count; member_distances_m=@($team.metrics.distance_travelled)}
}
Check ([Math]::Abs($summary.cases.paired.end_gap_m - $summary.cases.off.end_gap_m) -gt 0.5) 'The feature did not change the measured trajectory'
Write-Json (Join-Path $OutputDirectory 'summary.json') $summary
Write-Output 'PASS: the two free NPCs explored together, with independent, single-sided and manually held controls.'
