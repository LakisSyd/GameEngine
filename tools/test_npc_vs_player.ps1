[CmdletBinding()]
param(
    [string]$Executable,
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [uint32]$Seed = 73,
    [ValidateSet(-1, 1)][int]$Side = 1,
    [switch]$WithSirius
)

$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
if (!$Executable) { $Executable = Join-Path $project 'x64/Debug/DX_FrameWork.exe' }
if (!(Test-Path -LiteralPath $Executable -PathType Leaf)) { throw 'Build Debug x64 first.' }
$null = New-Item -ItemType Directory -Force -Path $OutputDirectory
$OutputDirectory = (Resolve-Path -LiteralPath $OutputDirectory).Path
if (Get-ChildItem -LiteralPath $OutputDirectory -Force | Select-Object -First 1) {
    throw "Use an empty output directory: $OutputDirectory"
}
function Clone-Value($value) { $value | ConvertTo-Json -Depth 100 | ConvertFrom-Json }
function Write-Json([string]$path, $value) {
    [IO.File]::WriteAllText($path,
        (ConvertTo-Json -InputObject $value -Depth 100 -Compress),
        [Text.UTF8Encoding]::new($false))
}

$scene = Get-Content -LiteralPath (Join-Path $project 'levels/CombatTrainingGround.json') `
    -Raw -Encoding UTF8 | ConvertFrom-Json
$first = $scene.objects | Where-Object object_name -eq 'Iridian Arena NPC'
$enemy = $scene.objects | Where-Object object_name -eq 'Sirius Arena NPC'
$player = $scene.objects | Where-Object has_player_tag
$rifle = $scene.objects | Where-Object entity_id -eq $first.equipped_weapon
if (!$first -or !$enemy -or !$player -or !$rifle) { throw 'Missing arena actors.' }
$second = Clone-Value $first
$secondRifle = Clone-Value $rifle
$second.id = $second.entity_id = 200
$second.object_name = 'Iridian Arena NPC 2'
$second.equipped_weapon = 201
$second.inventory_slots[0] = 201
$secondRifle.id = $secondRifle.entity_id = 201
$secondRifle.weapon_owner = 200
$scene.objects += @($second, $secondRifle)
$enemy.active = [bool]$WithSirius
$enemy.position = @{x=(7.0 * $Side); y=3.05; z=5.0}
$enemy.rotation.y = 0.0
$first.position = @{x=(5.0 * $Side); y=3.05; z=-4.0}
$second.position = @{x=(7.5 * $Side); y=3.05; z=-6.5}
$player.position = @{x=(5.0 * $Side); y=3.05; z=3.0}
if ($WithSirius) {
    $player | Add-Member -NotePropertyName has_faction -NotePropertyValue $true -Force
    $player | Add-Member -NotePropertyName faction_id -NotePropertyValue 1 -Force
    $enemy.npc_health = $enemy.npc_max_health = 10000.0
}
$first.rotation.y = $second.rotation.y = [Math]::PI
foreach ($actor in @($first, $second)) {
    $actor.npc_health = $actor.npc_max_health = 10000.0
    $actor.npc_combat_wander_until_contact = $false
    foreach ($module in @('perception','engagement','pursuit','stationary_fire',
            'search','automatic_tactics','cover_selection','dynamic_cover',
            'peek_cycle','cover_reposition','squad_tactics','squad_radio')) {
        $actor.('npc_module_' + $module) = $true
    }
}
$scenePath = Join-Path $OutputDirectory 'scene.json'
Write-Json $scenePath $scene

# The script uses the real spawned Player entity, Bullet proxy and weapon.
# Short moves vary the angle; shots are aimed from the player's current body
# at the opening where the NPCs first acquire contact.
$actions = [Collections.Generic.List[object]]::new()
foreach ($tick in @(90, 150, 210, 270, 330, 390, 450, 510, 570, 630)) {
    $actions.Add(@{tick=$tick; faction='player'; actor=0;
        action='fire'; position=@((5.0 * $Side), 4.45, -4.0)})
}
foreach ($step in @(
        @{tick=180; x=4.0; z=2.0},
        @{tick=300; x=3.0; z=1.0},
        @{tick=420; x=4.0; z=2.0},
        @{tick=540; x=5.0; z=3.0})) {
    $actions.Add(@{tick=$step.tick; faction='player'; actor=0;
        action='move'; position=@(($step.x * $Side), 3.05, $step.z)})
}
$scriptPath = Join-Path $OutputDirectory 'player-actions.json'
Write-Json $scriptPath @($actions)
$scenarioPath = Join-Path $OutputDirectory 'scenarios.json'
Write-Json $scenarioPath @(@{id='pair_vs_player'; scene=$scenePath;
    iridian=2; sirius=$(if ($WithSirius) { 1 } else { 0 }); player_target=$true; ticks=900; hz=60;
    layout='authored'; knowledge='unaware'; profile='authored';
    script=$scriptPath})
$runs = Join-Path $OutputDirectory 'runs'
& (Join-Path $project 'scripts/test_npc_battles.ps1') `
    -Executable $Executable -ScenarioFile $scenarioPath -OutputDirectory $runs `
    -Seed $Seed -VerifyReplay
$report = Get-Content -LiteralPath (Join-Path $runs "pair_vs_player-$Seed.json") `
    -Raw -Encoding UTF8 | ConvertFrom-Json
$allies = @($report.actors | Where-Object faction -eq 'iridian' | Sort-Object entity)
$acceptedShots = @($report.script_actions | Where-Object {
    $_.action -eq 'fire' -and $_.accepted
})
$flankerContacts = @($report.events | Where-Object {
    $_.kind -eq 'contact_changed' -and $_.npc -eq $allies[1].entity
} | Sort-Object frame)
$firstOtherContact = @($flankerContacts | Where-Object {
    $_.target -ne $report.player_target.entity
} | Select-Object -First 1)
$supportContacts = @($report.events | Where-Object {
    $_.kind -eq 'contact_changed' -and $_.npc -eq $allies[0].entity -and
    $_.target -ne $report.player_target.entity
})
if ($WithSirius -and ($flankerContacts.Count -lt 1 -or
    $flankerContacts[0].target -ne $report.player_target.entity -or
    ($firstOtherContact.Count -gt 0 -and $firstOtherContact[0].frame -lt 480) -or
    $supportContacts.Count -lt 1)) {
    throw 'The pair did not divide the player flank and Sirius contact.'
}
if ($allies.Count -ne 2 -or !$report.player_target -or
    $acceptedShots.Count -lt 3 -or
    $allies[0].metrics.contact_acquisitions -eq 0 -or
    $allies[1].metrics.contact_acquisitions -eq 0 -or
    $allies[0].metrics.shots -eq 0 -or $allies[1].metrics.shots -eq 0 -or
    $allies[0].metrics.stuck_episodes -ne 0 -or
    $allies[1].metrics.stuck_episodes -ne 0 -or
    $allies[0].metrics.duplicate_cover_actor_seconds -ne 0 -or
    $allies[1].metrics.duplicate_cover_actor_seconds -ne 0 -or
    $report.dropped_events -ne 0) {
    throw 'The squad did not jointly fight the moving, firing player.'
}
Write-Output ("PASS: player fired {0} times; NPC pair fired {1}+{2} shots." -f `
    $acceptedShots.Count, $allies[0].metrics.shots, $allies[1].metrics.shots)
