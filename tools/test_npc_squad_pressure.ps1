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
function Write-Json([string]$Path, $Value) {
    [IO.File]::WriteAllText($Path,
        (ConvertTo-Json -InputObject $Value -Depth 100 -Compress),
        [Text.UTF8Encoding]::new($false))
}

$template = Join-Path $OutputDirectory 'template.json'
& (Join-Path $project 'scripts/build_npc_cover_fixture.ps1') `
    -Scene (Join-Path $project 'levels/CombatTrainingGround.json') -Output $template
$scene = Get-Content -LiteralPath $template -Raw -Encoding UTF8 | ConvertFrom-Json
$support = $scene.objects | Where-Object object_name -eq 'Iridian Arena NPC'
$flanker = $scene.objects | Where-Object object_name -eq 'Iridian Arena NPC (cover fixture ally)'
$enemy = $scene.objects | Where-Object object_name -eq 'Sirius Arena NPC'
if (!$support -or !$flanker -or !$enemy) { throw 'Missing squad fixture actors.' }

$support.position = @{x=3.0; y=3.05; z=2.0}
$support.rotation = @{x=0.0; y=1.89; z=0.0}
$flanker.position = @{x=0.12; y=3.05; z=-4.0}
$flanker.rotation = @{x=0.0; y=3.1415927; z=0.0}
$enemy.position = @{x=0.0; y=3.05; z=4.0}
$markers = @($scene.objects | Where-Object has_npc_cover_point | Sort-Object entity_id)
if ($markers.Count -ne 2) { throw 'Missing cover markers.' }
for ($i = 0; $i -lt 2; $i++) {
    $sign = 2 * $i - 1
    $markers[$i].position = @{x=(2.0 * $sign); y=3.05; z=-2.0}
    $markers[$i].npc_cover_peek_offset = @((5.0 * $sign), 0.0, 0.0)
    $markers[$i].npc_cover_allow_opposite_peek = $false
}
# Keep the target alive long enough to verify the route, not merely the role.
$enemy.npc_health = $enemy.npc_max_health = 10000.0
foreach ($actor in @($support, $flanker)) {
    $actor.npc_squad_id = 4
    foreach ($module in @('squad_tactics', 'perception', 'engagement', 'pursuit',
            'stationary_fire', 'search', 'cover_selection', 'dynamic_cover',
            'peek_cycle', 'cover_reposition')) {
        $actor.("npc_module_" + $module) = $true
    }
    $actor.npc_combat_wander_until_contact = $false
}
$scenePath = Join-Path $OutputDirectory 'scene.json'
Write-Json $scenePath $scene
$scenariosPath = Join-Path $OutputDirectory 'scenarios.json'
Write-Json $scenariosPath @(@{id='wall_pressure'; scene=$scenePath;
    iridian=2; sirius=1; ticks=900; hz=60; layout='authored';
    knowledge='unaware'; profile='authored'})
$runs = Join-Path $OutputDirectory 'runs'
& (Join-Path $project 'scripts/test_npc_battles.ps1') `
    -Executable $Executable -ScenarioFile $scenariosPath -OutputDirectory $runs `
    -Seed 73 -VerifyReplay

$report = Get-Content -LiteralPath (Join-Path $runs 'wall_pressure-73.json') `
    -Raw -Encoding UTF8 | ConvertFrom-Json
$allies = @($report.actors | Where-Object faction -eq 'iridian' | Sort-Object entity)
$enemyReport = @($report.actors | Where-Object faction -eq 'sirius')
$roleChanges = @($report.events | Where-Object decision -eq 'squad_role')
if ($allies.Count -ne 2 -or $enemyReport.Count -ne 1 -or
    !$enemyReport[0].alive -or $report.dropped_events -ne 0 -or
    $allies[0].squad.role -ne 'suppressor' -or
    $allies[1].squad.role -ne 'flanker' -or
    $allies[0].metrics.shots -le 0 -or $allies[1].metrics.shots -le 0 -or
    $allies[1].metrics.contact_acquisitions -le 0 -or
    $roleChanges.Count -ne 2) {
    throw 'The squad did not jointly fire after the covered flank.'
}
Write-Output ("PASS: covered flank acquired contact; suppressor fired {0} shots, flanker fired {1}." -f `
    $allies[0].metrics.shots, $allies[1].metrics.shots)
