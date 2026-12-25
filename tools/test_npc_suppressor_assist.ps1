[CmdletBinding()]
param(
    [string]$Executable,
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [ValidateRange(1, 600)][int]$TimeoutSeconds = 120
)

$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
if (!$Executable) {
    $Executable = Join-Path $project 'x64\Debug\DX_FrameWork.exe'
}
if (!(Test-Path -LiteralPath $Executable -PathType Leaf)) {
    throw 'Build Debug x64 first or pass -Executable.'
}

$null = New-Item -ItemType Directory -Force -Path $OutputDirectory
$OutputDirectory = (Resolve-Path -LiteralPath $OutputDirectory).Path
if (Get-ChildItem -LiteralPath $OutputDirectory -Force | Select-Object -First 1) {
    throw "Use an empty output directory: $OutputDirectory"
}

function Copy-Record($Record) {
    ConvertTo-Json -InputObject $Record -Depth 100 -Compress | ConvertFrom-Json
}
function Write-Json([string]$Path, $Value) {
    [IO.File]::WriteAllText($Path,
        (ConvertTo-Json -InputObject $Value -Depth 100 -Compress),
        [Text.UTF8Encoding]::new($false))
}

$arena = Get-Content -LiteralPath (Join-Path $project 'levels/CombatTrainingGround.json') `
    -Raw -Encoding UTF8 | ConvertFrom-Json
$floor = $arena.objects | Where-Object object_name -eq 'Combat Arena Floor'
$iridianTemplate = $arena.objects | Where-Object object_name -eq 'Iridian Arena NPC'
$siriusTemplate = $arena.objects | Where-Object object_name -eq 'Sirius Arena NPC'
$iridianWeaponTemplate = $arena.objects |
    Where-Object entity_id -eq $iridianTemplate.equipped_weapon
$siriusWeaponTemplate = $arena.objects |
    Where-Object entity_id -eq $siriusTemplate.equipped_weapon
if (!$floor -or !$iridianTemplate -or !$siriusTemplate -or
    !$iridianWeaponTemplate -or !$siriusWeaponTemplate) {
    throw 'Missing CombatTrainingGround fixture records.'
}

function New-Actor($Template, $WeaponTemplate, [int]$EntityId,
    [int]$WeaponId, [string]$Name, [float]$X, [float]$Z) {
    $actor = Copy-Record $Template
    $weapon = Copy-Record $WeaponTemplate
    $actor.id = $actor.entity_id = $EntityId
    $weapon.id = $weapon.entity_id = $WeaponId
    $actor.object_name = $Name
    $actor.position = @{x=$X; y=3.05; z=$Z}
    $actor.rotation = @{x=0.0; y=3.1415927; z=0.0}
    $actor.equipped_weapon = $WeaponId
    $actor.inventory_slots[0] = $WeaponId
    $weapon.weapon_owner = $EntityId
    @($actor, $weapon)
}

$supportPair = New-Actor $iridianTemplate $iridianWeaponTemplate `
    610 710 'Suppressor assist QA' 0.0 -4.0
$flankerPair = New-Actor $iridianTemplate $iridianWeaponTemplate `
    611 711 'Flanker witness QA' 0.0 0.0
$enemyPair = New-Actor $siriusTemplate $siriusWeaponTemplate `
    612 712 'Enemy QA' 0.0 6.0
$support = $supportPair[0]
$flanker = $flankerPair[0]
$enemy = $enemyPair[0]
$flankerPair[1].weapon_damage = 1.0

foreach ($actor in @($support, $flanker)) {
    $actor.npc_squad_id = 17
    $actor.npc_module_squad_tactics = $true
    $actor.npc_module_squad_radio = $true
    $actor.npc_module_perception = $true
    $actor.npc_module_engagement = $true
    $actor.npc_module_pursuit = $true
    $actor.npc_module_stationary_fire = $true
    $actor.npc_module_moving_fire = $false
    $actor.npc_module_search = $false
    $actor.npc_module_automatic_tactics = $false
    $actor.npc_module_cover_selection = $false
    $actor.npc_module_dynamic_cover = $false
    $actor.npc_module_peek_cycle = $false
    $actor.npc_module_cover_reposition = $false
    $actor.npc_combat_wander_until_contact = $true
    $actor.npc_patrol_enabled = $false
}
$enemy.npc_squad_id = 0
$enemy.npc_module_squad_tactics = $false
$enemy.npc_combat_wander_until_contact = $false
$enemy.npc_patrol_enabled = $false
$enemy.invulnerable = $true

$scene = Copy-Record $arena
$scene.objects = @($floor) + $supportPair + $flankerPair + $enemyPair
$scenePath = Join-Path $OutputDirectory 'scene.json'
Write-Json $scenePath $scene
$scenarios = @(@{id='suppressor_assist'; scene=$scenePath; iridian=2;
    sirius=1; ticks=360; hz=60; layout='authored'; knowledge='unaware';
    profile='authored'})
$scenarioPath = Join-Path $OutputDirectory 'scenarios.json'
Write-Json $scenarioPath $scenarios

$runs = Join-Path $OutputDirectory 'runs'
& (Join-Path $project 'scripts\test_npc_battles.ps1') `
    -Executable $Executable -ScenarioFile $scenarioPath -OutputDirectory $runs `
    -Seed 73 -VerifyReplay -TimeoutSeconds $TimeoutSeconds

$report = Get-Content -LiteralPath `
    (Join-Path $runs 'suppressor_assist-73.json') -Raw -Encoding UTF8 |
    ConvertFrom-Json
$allies = @($report.actors | Where-Object faction -eq 'iridian' |
    Sort-Object entity)
if ($allies.Count -ne 2) { throw 'Expected two Iridian actors.' }
$supportReport = $allies[0]
$contact = @($report.events | Where-Object {
    $_.npc -eq $supportReport.entity -and $_.kind -eq 'contact_changed' -and
    $_.visible
})
if ($supportReport.squad.role -ne 'suppressor') {
    throw 'The first ally was not assigned the suppressor role.'
}
if ($contact.Count -eq 0 -or $supportReport.metrics.contact_acquisitions -eq 0) {
    throw 'Suppressor never moved out of the friendly firing lane and confirmed the target.'
}
if ($supportReport.metrics.shots -eq 0) {
    throw 'Suppressor confirmed the target but still never fired.'
}

Write-Output ("PASS: suppressor acquired personal contact at frame {0} and fired {1} shots." -f `
    $contact[0].frame, $supportReport.metrics.shots)
