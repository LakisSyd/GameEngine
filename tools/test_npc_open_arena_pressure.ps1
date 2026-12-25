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
    $value | ConvertTo-Json -Depth 100 | ConvertFrom-Json
}
function Write-Json([string]$path, $value) {
    [IO.File]::WriteAllText($path,
        (ConvertTo-Json -InputObject $value -Depth 100 -Compress),
        [Text.UTF8Encoding]::new($false))
}

$cases = foreach ($side in @(-1, 1)) {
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
    $support.position = @{x=(5.0 * $side); y=3.05; z=-4.0}
    $flanker.position = @{x=(4.0 * $side); y=3.05; z=-7.0}
    $enemy.position = @{x=($(if ($side -lt 0) { -4.0 } else { 5.0 })); y=3.05; z=3.0}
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
    $scene.objects += @($flanker, $flankerRifle)
    $id = if ($side -lt 0) { 'arena_left' } else { 'arena_right' }
    $scenePath = Join-Path $OutputDirectory "$id.json"
    Write-Json $scenePath $scene
    @{id=$id; scene=$scenePath; iridian=2; sirius=1; ticks=900; hz=60;
        layout='authored'; knowledge='unaware'; profile='authored'}
}
$scenarioPath = Join-Path $OutputDirectory 'scenarios.json'
Write-Json $scenarioPath $cases
$runs = Join-Path $OutputDirectory 'runs'
& (Join-Path $project 'scripts/test_npc_battles.ps1') `
    -Executable $Executable -ScenarioFile $scenarioPath -OutputDirectory $runs `
    -Seed 73 -VerifyReplay

foreach ($case in $cases) {
    $report = Get-Content -LiteralPath (Join-Path $runs "$($case.id)-73.json") `
        -Raw -Encoding UTF8 | ConvertFrom-Json
    $allies = @($report.actors | Where-Object faction -eq 'iridian' | Sort-Object entity)
    if ($allies.Count -ne 2 -or $report.dropped_events -ne 0 -or
        $allies[0].squad.role -ne 'suppressor' -or
        $allies[1].squad.role -ne 'flanker' -or
        $allies[0].metrics.shots -le 0 -or $allies[1].metrics.shots -le 0 -or
        $allies[1].metrics.contact_acquisitions -le 0 -or
        [Math]::Abs($allies[1].final_position[0]) -ge 13.0) {
        throw "The squad did not jointly attack away from the perimeter wall: $($case.id)"
    }
    Write-Output ("{0}: suppressor {1} shots, flanker {2} shots." -f `
        $case.id, $allies[0].metrics.shots, $allies[1].metrics.shots)
}
Write-Output 'PASS: both arena placements produce joint fire and exact replays.'
