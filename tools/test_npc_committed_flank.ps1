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
function Clone-Value($value) {
    ConvertTo-Json -InputObject $value -Depth 100 | ConvertFrom-Json
}
function Write-Json([string]$path, $value) {
    [IO.File]::WriteAllText($path, (ConvertTo-Json -InputObject $value -Depth 100),
        [Text.UTF8Encoding]::new($false))
}

$scene = Get-Content -LiteralPath (Join-Path $project 'levels/CombatTrainingGround.json') `
    -Raw -Encoding UTF8 | ConvertFrom-Json
$support = $scene.objects | Where-Object object_name -eq 'Iridian Arena NPC'
$enemy = $scene.objects | Where-Object object_name -eq 'Sirius Arena NPC'
$rifle = $scene.objects | Where-Object entity_id -eq $support.equipped_weapon
if (!$support -or !$enemy -or !$rifle) { throw 'Missing arena actors or rifle.' }
$flanker = Clone-Value $support
$flankerRifle = Clone-Value $rifle
$flanker.id = $flanker.entity_id = 200
$flanker.object_name = 'Iridian Arena NPC 2'
$flanker.equipped_weapon = 201
$flanker.inventory_slots[0] = 201
$flankerRifle.id = $flankerRifle.entity_id = 201
$flankerRifle.weapon_owner = 200
$support.position = @{x=-5.0; y=3.05; z=-4.0}
$flanker.position = @{x=-10.0; y=3.05; z=-10.0}
$enemy.position = @{x=-4.0; y=3.05; z=3.0}
foreach ($actor in @($support, $flanker, $enemy)) {
    $actor.rotation.y = if ($actor.faction_id -eq 0) { [Math]::PI } else { 0.0 }
    $actor.npc_health = $actor.npc_max_health = 10000.0
    $actor.npc_combat_wander_until_contact = $false
    foreach ($module in @('perception','engagement','pursuit','stationary_fire',
            'search','automatic_tactics','cover_selection','dynamic_cover',
            'peek_cycle','cover_reposition','squad_tactics','squad_radio')) {
        $actor.('npc_module_' + $module) = $true
    }
}
# Медленный боец идёт к рабочему углу больше четырёх секунд. Старый таймер
# ошибочно объявлял такой путь неудачным ещё до личного контакта.
$flanker.npc_speed = 0.8
$flanker.npc_allow_running = $false
$scene.objects += @($flanker, $flankerRifle)
$scenePath = Join-Path $OutputDirectory 'scene.json'
$mirrorPath = Join-Path $OutputDirectory 'sirius-scene.json'
$casesPath = Join-Path $OutputDirectory 'cases.json'
Write-Json $scenePath $scene
$mirror = Clone-Value $scene
foreach ($actor in @($mirror.objects | Where-Object has_npc_combat)) {
    $actor.faction_id = 1 - [int]$actor.faction_id
}
Write-Json $mirrorPath $mirror
$cases = @(
    @{id='slow_flank'; scene=$scenePath; iridian=2; sirius=1; ticks=1200;
        hz=60; layout='authored'; knowledge='unaware'; profile='authored'},
    @{id='slow_flank_sirius'; scene=$mirrorPath; iridian=1; sirius=2;
        ticks=1200; hz=60; layout='authored'; knowledge='unaware'; profile='authored'}
)
Write-Json $casesPath $cases
$runs = Join-Path $OutputDirectory 'runs'
& (Join-Path $project 'scripts/test_npc_battles.ps1') `
    -Executable $Executable -ScenarioFile $casesPath -OutputDirectory $runs `
    -Seed 73 -VerifyReplay

foreach ($case in $cases) {
    $report = Get-Content -LiteralPath (Join-Path $runs "$($case.id)-73.json") `
        -Raw -Encoding UTF8 | ConvertFrom-Json
    $alliedFaction = if ($case.id -eq 'slow_flank') { 'iridian' } else { 'sirius' }
    $flankerReport = @($report.actors | Where-Object {
        $_.faction -eq $alliedFaction -and $_.squad.role -eq 'flanker'
    })
    if ($flankerReport.Count -ne 1 -or $report.dropped_events -ne 0) {
        throw "The $($case.id) fixture did not complete with full telemetry."
    }
    $fighter = $flankerReport[0]
    $orders = @($report.events | Where-Object {
        $_.npc -eq $fighter.entity -and $_.decision -eq 'squad_assist'
    })
    $contacts = @($report.events | Where-Object {
        $_.npc -eq $fighter.entity -and $_.kind -eq 'contact_changed'
    })
    if ($orders.Count -ne 1 -or $orders[0].chosen -ne 'take_flank' -or
        !$contacts -or $contacts[0].frame -lt 300 -or
        $fighter.metrics.contact_acquisitions -lt 1 -or
        $fighter.metrics.distance_travelled -lt 3.0 -or
        $fighter.metrics.shots -lt 1) {
        throw "The $($case.id) flanker abandoned its committed route before finding a firing angle."
    }
    Write-Output ("PASS {0}: kept one long route, acquired contact and fired {1} shots." -f `
        $case.id, $fighter.metrics.shots)
}
