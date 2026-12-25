[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$Executable,
    [uint32[]]$Seed = @(11, 73),
    [switch]$MeasureOnly
)
$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
$dir = [IO.Directory]::CreateDirectory([IO.Path]::GetFullPath($OutputDirectory)).FullName
if (Get-ChildItem -LiteralPath $dir -Force | Select-Object -First 1) { throw 'Use an empty output directory.' }
function Write-Json($path, $data) {
    [IO.File]::WriteAllText($path, (ConvertTo-Json -InputObject $data -Depth 100), [Text.UTF8Encoding]::new($false))
}
$template = Join-Path $dir 'template.json'
& (Join-Path $project 'scripts/build_npc_cover_fixture.ps1') -Scene (Join-Path $project 'levels/CombatTrainingGround.json') -Output $template
$actions = Join-Path $dir 'actions.json'
Write-Json $actions @(@{tick=1; faction='sirius'; actor=0; action='hold'})
$cases = foreach ($mode in @('armed_walk','module_off','return_fire')) {
    $scene = Get-Content -LiteralPath $template -Raw -Encoding UTF8 | ConvertFrom-Json
    # Two armed actors can observe the stationary test target. Low fixture damage
    # keeps the target available for successive peeks throughout the measurement.
    foreach ($actor in @($scene.objects | Where-Object { $_.has_npc_combat -and $_.faction_id -eq 0 })) {
        $actor.npc_module_moving_fire = $mode -ne 'module_off'
        $actor.npc_module_stationary_fire = $true
        $actor.npc_module_peek_cycle = $true
        $actor.npc_module_cover_reposition = $true
    }
    if ($mode -eq 'return_fire') {
        # A stationary opponent runs normal sight, aim, reload and damage.
        # The other two actors still own their decisions and reservations.
        $target = $scene.objects | Where-Object { $_.has_npc_combat -and $_.faction_id -eq 1 }
        $target.npc_module_stationary_fire = $true
        $target.npc_module_pursuit = $false
        $target.npc_module_search = $false
        $target.npc_module_squad_tactics = $false
        $target.npc_patrol_enabled = $false
    } else {
        foreach ($weapon in @($scene.objects | Where-Object has_weapon)) { $weapon.weapon_damage = 0.1 }
    }
    $scenePath = Join-Path $dir "$mode.json"
    Write-Json $scenePath $scene
    $case = @{id=$mode; scene=$scenePath; iridian=2; sirius=1; ticks=1800; hz=60; layout='authored'; knowledge='unaware'; profile='authored'}
    if ($mode -ne 'return_fire') { $case.script = $actions }
    $case
}
$casesPath = Join-Path $dir 'cases.json'
Write-Json $casesPath $cases
$runs = Join-Path $dir 'runs'
& (Join-Path $project 'scripts/test_npc_battles.ps1') -Executable $Executable -ScenarioFile $casesPath -OutputDirectory $runs -Seed $Seed -VerifyReplay
foreach ($s in $Seed) {
    foreach ($case in $cases) {
        $r = Get-Content -LiteralPath (Join-Path $runs "$($case.id)-$s.json") -Raw | ConvertFrom-Json
        if ($r.frames -ne 1800 -or $r.dropped_events -or $r.metrics.sprint_shots -or $r.metrics.shots_without_confirmed_contact -or !$r.metrics.shots) { throw 'Invalid stationary-target trial.' }
        if ($case.id -eq 'return_fire') {
            $opponent = $r.actors | Where-Object faction -eq 'sirius'
            if (!$opponent.metrics.shots -or $opponent.metrics.distance_travelled -gt 0.5) { throw 'The opponent must fire from its starting position.' }
            continue
        }
        if (!$r.script_actions[0].accepted) { throw 'Stationary target command was rejected.' }
        if (!$MeasureOnly) {
            if ($null -eq $r.metrics.moving_fire_shots -or
                (($r.metrics.moving_fire_shots -gt 0) -ne ($case.id -eq 'armed_walk'))) { throw "Unexpected moving fire in $($case.id) seed $s" }
            $holder = @($r.actors | Where-Object { $_.metrics.cover_arrivals -gt 0 })
            if ($holder.Count -ne 1 -or $holder[0].metrics.cover_switches -or
                $holder[0].metrics.peek_attempts - $holder[0].metrics.peeks_without_shot -lt 3) { throw 'Productive cover was not exercised.' }
            if (@($r.events | Where-Object { $_.npc -eq $holder[0].entity -and $_.decision -eq 'cover_search' -and $_.chosen -eq 'keep' }).Count) { throw 'The protected actor searched again without a change of conditions.' }
        }
    }
}
