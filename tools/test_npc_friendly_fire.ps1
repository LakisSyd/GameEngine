[CmdletBinding()]
param(
    [string]$Executable,
    [Parameter(Mandatory = $true)][string]$OutputDirectory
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
function Write-Json([string]$path, $value) {
    [IO.File]::WriteAllText($path,
        (ConvertTo-Json -InputObject $value -Depth 100 -Compress),
        [Text.UTF8Encoding]::new($false))
}

$scene = Get-Content -LiteralPath (Join-Path $project 'levels/CombatTrainingGround.json') `
    -Raw -Encoding UTF8 | ConvertFrom-Json
$shooter = $scene.objects | Where-Object object_name -eq 'Iridian Arena NPC'
$enemy = $scene.objects | Where-Object object_name -eq 'Sirius Arena NPC'
$rifle = $scene.objects | Where-Object entity_id -eq $shooter.equipped_weapon
if (!$shooter -or !$enemy -or !$rifle) { throw 'Missing arena actors or rifle.' }
$ally = $shooter | ConvertTo-Json -Depth 100 | ConvertFrom-Json
$allyRifle = $rifle | ConvertTo-Json -Depth 100 | ConvertFrom-Json
$ally.id = $ally.entity_id = 200
$ally.object_name = 'Iridian Arena Friendly Fire Ally'
$ally.equipped_weapon = 201
$ally.inventory_slots[0] = 201
$allyRifle.id = $allyRifle.entity_id = 201
$allyRifle.weapon_owner = 200
$scene.objects += @($ally, $allyRifle)

# The ally sits just outside the centered ray, yet inside the rifle's spread.
# No opponent may fire, so any damage on the ally is a friendly-fire regression.
$shooter.position = @{x=5.0; y=3.05; z=-4.0}
$ally.position = @{x=5.65; y=3.05; z=-1.0}
$enemy.position = @{x=5.0; y=3.05; z=3.0}
$shooter.rotation.y = $ally.rotation.y = [Math]::PI
$enemy.rotation.y = 0.0
$rifle.weapon_ballistics.spread_degrees = 12.0
foreach ($actor in @($shooter, $ally, $enemy)) {
    $actor.npc_health = $actor.npc_max_health = 10000.0
    $actor.npc_combat_wander_until_contact = $false
    foreach ($module in @('automatic_tactics', 'cover_selection', 'dynamic_cover',
            'peek_cycle', 'cover_reposition', 'squad_tactics', 'squad_radio')) {
        $actor.('npc_module_' + $module) = $false
    }
}
foreach ($actor in @($ally, $enemy)) {
    foreach ($module in @('engagement', 'pursuit', 'stationary_fire')) {
        $actor.('npc_module_' + $module) = $false
    }
}
$scenePath = Join-Path $OutputDirectory 'scene.json'
Write-Json $scenePath $scene
$scenariosPath = Join-Path $OutputDirectory 'scenarios.json'
Write-Json $scenariosPath @(@{id='spread_friendly'; scene=$scenePath;
    iridian=2; sirius=1; ticks=900; hz=60; layout='authored';
    knowledge='unaware'; profile='authored'})
$runs = Join-Path $OutputDirectory 'runs'
& (Join-Path $project 'scripts/test_npc_battles.ps1') `
    -Executable $Executable -ScenarioFile $scenariosPath -OutputDirectory $runs `
    -Seed 73 -VerifyReplay
$report = Get-Content -LiteralPath (Join-Path $runs 'spread_friendly-73.json') `
    -Raw -Encoding UTF8 | ConvertFrom-Json
$friends = @($report.actors | Where-Object faction -eq 'iridian' | Sort-Object entity)
if ($friends.Count -ne 2) { throw 'Expected two allied NPCs in friendly-fire test.' }
$shooterReport = $friends[0]
$allyReport = $friends[1]
$enemyReport = $report.actors | Where-Object faction -eq 'sirius'
if (!$shooterReport -or !$allyReport -or !$enemyReport -or
    $shooterReport.metrics.shots -le 0 -or
    $allyReport.metrics.damage_taken -ne 0 -or
    $enemyReport.metrics.shots -ne 0 -or $report.dropped_events -ne 0) {
    throw 'Friendly-fire spread test failed: shooter must fire without injuring an unarmed ally.'
}
Write-Output ("PASS: shooter fired {0} shots; ally took no damage." -f `
    $shooterReport.metrics.shots)
