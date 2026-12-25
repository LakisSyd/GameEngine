[CmdletBinding()]
param(
    [string]$Executable,
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [ValidateRange(1, 600)][int]$TimeoutSeconds = 120
)

$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
if (!$Executable) {
    $Executable = @((Join-Path (Split-Path -Parent $project) 'x64/Debug/DX_FrameWork.exe'),
        (Join-Path $project 'x64/Debug/DX_FrameWork.exe')) |
        Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } |
        ForEach-Object { Get-Item -LiteralPath $_ } | Sort-Object LastWriteTimeUtc -Descending |
        Select-Object -First 1 -ExpandProperty FullName
}
if (!$Executable) { throw 'Build Debug x64 first or pass -Executable.' }
$Executable = (Resolve-Path -LiteralPath $Executable).Path
$null = New-Item -ItemType Directory -Force -Path $OutputDirectory
$OutputDirectory = (Resolve-Path -LiteralPath $OutputDirectory).Path
if (Get-ChildItem -LiteralPath $OutputDirectory -Force | Select-Object -First 1) {
    throw "Use an empty output directory: $OutputDirectory"
}

function Write-Json([string]$Path, $Value) {
    [IO.File]::WriteAllText($Path, (ConvertTo-Json -InputObject $Value -Depth 100),
        [Text.UTF8Encoding]::new($false))
}
function Clone($Value) {
    ConvertTo-Json -InputObject $Value -Depth 100 | ConvertFrom-Json
}
function Require([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw "$Message. See $OutputDirectory" }
}
$arena = Get-Content -LiteralPath (Join-Path $project 'levels/CombatTrainingGround.json') -Raw -Encoding UTF8 |
    ConvertFrom-Json
$floor = $arena.objects | Where-Object object_name -eq 'Combat Arena Floor'
$wall = $arena.objects | Where-Object object_name -eq 'Central High Wall'
$defender = $arena.objects | Where-Object object_name -eq 'Iridian Arena NPC'
$enemy = $arena.objects | Where-Object object_name -eq 'Sirius Arena NPC'
$point = $arena.objects | Where-Object { $_.has_npc_cover_point -and $_.entity_id -eq 100 }
$defenderGun = $arena.objects | Where-Object entity_id -eq $defender.equipped_weapon
$enemyGun = $arena.objects | Where-Object entity_id -eq $enemy.equipped_weapon
Require ($floor -and $wall -and $defender -and $enemy -and $point -and $defenderGun -and $enemyGun) 'Missing arena fixture'
$buddy = Clone $defender
$buddy.id = $buddy.entity_id = 310
$buddy.object_name = 'QA autonomous reload partner'
$buddyGun = Clone $defenderGun
$buddyGun.id = $buddyGun.entity_id = 410
$buddyGun.weapon_owner = $buddy.entity_id
$buddy.equipped_weapon = $buddy.inventory_slots[0] = $buddyGun.entity_id

# The defender enters the actual authored point from the same side used in
# the local-cover regression. The partner stands away from the route and sight ray.
$floor.position = @{x=0.0; y=2.0; z=0.0}
$floor.scale = @{x=5.5; y=1.0; z=5.5}
$wall.position = @{x=0.0; y=3.9; z=0.0}
$wall.scale = @{x=3.6; y=1.9; z=0.7}
$defender.position = @{x=5.5; y=3.05; z=-1.5}
$defender.rotation = @{x=0.0; y=2.8753406; z=0.0}
$buddy.position = @{x=-4.5; y=3.05; z=-3.0}
$enemy.position = @{x=4.0; y=3.05; z=4.0}
$enemy.rotation = @{x=0.0; y=-0.266252; z=0.0}
$point.position = @{x=2.5; y=3.05; z=-2.0}
$point.npc_cover_peek_offset = @(2.3, 0.0, 0.0)
$point.npc_cover_allow_opposite_peek = $false
$point.npc_cover_crouched = $false
$point.npc_cover_enabled = $true
$point.npc_cover_protection_height = 1.65
foreach ($actor in @($defender, $buddy, $enemy)) {
    $actor.npc_combat_wander_until_contact = $false
    $actor.npc_patrol_enabled = $false
    foreach ($module in @('perception', 'engagement', 'pursuit', 'stationary_fire', 'moving_fire',
        'search', 'automatic_tactics', 'cover_selection', 'peek_cycle', 'cover_reposition',
        'dynamic_cover', 'incoming_fire_reaction', 'squad_tactics')) {
        $actor.("npc_module_" + $module) = $false
    }
}
foreach ($module in @('perception', 'engagement', 'pursuit', 'cover_selection', 'peek_cycle')) {
    $defender.("npc_module_" + $module) = $true
}
$defender.npc_tactical_selected_style = 3
$defender.npc_tactical_hide_duration = 6.0
$defender.npc_squad_id = $buddy.npc_squad_id = 7
$arena.objects = @($floor, $wall, $defender, $enemy, $buddy, $point, $defenderGun, $enemyGun, $buddyGun)
$cases = foreach ($case in @('individual','squad','explicit_empty')) {
    $enabled = $case -ne 'individual'
    $defender.npc_module_squad_tactics = $buddy.npc_module_squad_tactics = $enabled
    $scene = Join-Path $OutputDirectory "$case-scene.json"
    Write-Json $scene $arena
    $rounds = if ($case -eq 'explicit_empty') { 0 } else { 2 }
    $script = Join-Path $OutputDirectory "$case-actions.json"
    $actions = @(
        @{tick=1; faction='sirius'; actor=0; action='hold'},
        @{tick=1; faction='iridian'; actor=0; action='magazine'; rounds=$rounds},
        @{tick=1; faction='iridian'; actor=1; action='magazine'; rounds=2},
        @{tick=1; faction='iridian'; actor=1; action='reload'}
    )
    if ($case -eq 'explicit_empty') {
        # Request both in order before normal gameplay. By the second tick
        # the ordinary empty-magazine handler already owns the defender's timer.
        $actions += @{tick=1; faction='iridian'; actor=0; action='reload'}
    }
    Write-Json $script $actions
    @{id=$case; scene=$scene; iridian=2; sirius=1; ticks=360; hz=60
        layout='authored'; knowledge='unaware'; profile='authored'; script=$script}
}
$casePath = Join-Path $OutputDirectory 'scenarios.json'
Write-Json $casePath $cases
$runs = Join-Path $OutputDirectory 'runs'
& (Join-Path $project 'scripts/test_npc_battles.ps1') -Executable $Executable -ScenarioFile $casePath `
    -OutputDirectory $runs -Seed 73 -VerifyReplay -TimeoutSeconds $TimeoutSeconds

# All three cases start the partner's real timer at tick 1, before the first
# WeaponSystem update. Account for one tick of floating-point rounding at expiry.
$endTick = [int][Math]::Round(60 * $buddyGun.weapon_ballistics.reload_duration)
$summary = [ordered]@{ seed=73; replay_verified=$true; partner_duration_ticks=$endTick; cases=@{} }
foreach ($case in $cases) {
    $report = Get-Content -LiteralPath (Join-Path $runs "$($case.id)-73.json") -Raw -Encoding UTF8 | ConvertFrom-Json
    $actors = @($report.actors | Where-Object faction -eq 'iridian' | Sort-Object entity)
    $def = $actors[0].entity
    Require ($actors.Count -eq 2 -and $report.frames -eq 360 -and $report.dropped_events -eq 0) 'Incomplete fixture'
    Require (@($report.script_actions | Where-Object { !$_.accepted }).Count -eq 0) 'A real weapon or command rejected the setup'
    Require (@($report.events | Where-Object { $_.npc -eq $def -and $_.kind -eq 'cover_assigned' }).Count -gt 0) 'Defender did not receive cover'
    $wait = @($report.events | Where-Object { $_.npc -eq $def -and $_.decision -eq 'squad_reload' -and $_.chosen -eq 'wait_for_partner' })
    $reload = @($report.events | Where-Object { $_.npc -eq $def -and $_.decision -eq 'protected_reload' -and $_.outcome -eq 'reload_started' })
    $summary.cases[$case.id] = [ordered]@{ wait_frames=@($wait | ForEach-Object { $_.frame }); reload_frames=@($reload | ForEach-Object { $_.frame }) }
    if ($case.id -eq 'individual') {
        Require ($wait.Count -eq 0 -and $reload.Count -eq 1 -and $reload[0].frame -lt $endTick) 'Control did not reload during partner reload'
    } elseif ($case.id -eq 'squad') {
        Require ($actors[0].squad.buddy -eq $actors[1].entity -and $wait.Count -eq 1 -and $wait[0].frame -lt $endTick) 'Partner did not cause exactly one defer decision'
        Require ($reload.Count -eq 1 -and $reload[0].frame -ge $endTick -and $reload[0].frame -le $endTick+1) 'Defender did not resume on partner timer completion'
    } else {
        $overlap = @($report.script_actions | Where-Object { $_.action -eq 'reload' -and $_.accepted })
        Require ($overlap.Count -eq 2 -and $wait.Count -eq 0 -and $reload.Count -eq 0) 'Explicit empty-magazine reload was intercepted'
    }
}
Write-Json (Join-Path $OutputDirectory 'summary.json') $summary
Write-Output 'PASS: a protected partial reload waited for its assigned partner; individual and explicit reload controls passed.'
