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

function Write-Json([string]$Path, $Value) {
    $json = ConvertTo-Json -InputObject $Value -Depth 100
    [IO.File]::WriteAllText($Path, $json, [Text.UTF8Encoding]::new($false))
}

# Both actors are held through the normal command API. This isolates applied
# DamageEvents from weapon damage while the full engine still ticks.
$arena = Get-Content -LiteralPath (Join-Path $project 'levels/CombatTrainingGround.json') -Raw -Encoding UTF8 |
    ConvertFrom-Json
$subject = @($arena.objects | Where-Object object_name -eq 'Iridian Arena NPC')
$other = @($arena.objects | Where-Object object_name -eq 'Sirius Arena NPC')
if ($subject.Count -ne 1 -or $other.Count -ne 1) { throw 'Expected the two authored NPCs.' }
$subject = $subject[0]
$other = $other[0]
$floor = @($arena.objects | Where-Object object_name -eq 'Combat Arena Floor')
$weapons = @($arena.objects | Where-Object {
    $_.entity_id -in @($subject.equipped_weapon, $other.equipped_weapon)
})
if ($floor.Count -ne 1 -or $weapons.Count -ne 2) { throw 'Fixture references are missing.' }
$arena.objects = @($floor[0], $subject, $other) + $weapons
$subject.position = @{x=-4.0; y=3.05; z=-15.0}
$other.position = @{x=4.0; y=3.05; z=-15.0}
foreach ($actor in @($subject, $other)) {
    $actor.npc_health = 100.0
    $actor.npc_max_health = 100.0
    $actor | Add-Member -NotePropertyName npc_patrol_enabled -NotePropertyValue $false -Force
    $actor | Add-Member -NotePropertyName npc_combat_wander_until_contact -NotePropertyValue $false -Force
    # Existing saved injuries must not contaminate the clean fixture.
    $actor.PSObject.Properties.Remove('body_damage')
    $actor.PSObject.Properties.Remove('npc_body_damage')
}
$scenePath = Join-Path $OutputDirectory 'body-damage-scene.json'
Write-Json $scenePath $arena

$parts = @('head', 'torso', 'left_arm', 'right_arm', 'left_leg', 'right_leg')
$cases = @(
    [pscustomobject]@{ id='intact'; part=$null; amounts=@(); expectedHealth=100.0; expectedPart=$null; expectedDamage=0.0 }
)
foreach ($part in $parts) {
    $amount = if ($part -in @('left_leg', 'right_leg')) { 31.0 } else { 30.0 }
    $cases += [pscustomobject]@{
        id=$part; part=$part; amounts=@($amount); expectedHealth=(100.0 - $amount)
        expectedPart=$part; expectedDamage=$amount
    }
}
$cases += [pscustomobject]@{
    id='accumulation'; part='left_leg'; amounts=@(15.0, 16.0)
    expectedHealth=69.0; expectedPart='left_leg'; expectedDamage=31.0
}
$cases += [pscustomobject]@{
    id='unspecified'; part=$null; amounts=@(30.0)
    expectedHealth=70.0; expectedPart='torso'; expectedDamage=30.0
}
$cases += [pscustomobject]@{
    id='saved_left_leg'; part=$null; amounts=@(); expectedHealth=100.0
    expectedPart='left_leg'; expectedDamage=31.0
}
$cases += [pscustomobject]@{
    id='control_walk'; part=$null; amounts=@(); expectedHealth=100.0
    expectedPart=$null; expectedDamage=0.0
}
$cases += [pscustomobject]@{
    id='injured_walk'; part='left_leg'; amounts=@(31.0); expectedHealth=69.0
    expectedPart='left_leg'; expectedDamage=31.0
}
$cases += [pscustomobject]@{
    id='lethal'; part='head'; amounts=@(120.0)
    expectedHealth=0.0; expectedPart='head'; expectedDamage=35.0
}

$scenarios = @()
foreach ($case in $cases) {
    $actions = @(
        @{ tick=1; faction='iridian'; actor=0; action='hold' },
        @{ tick=1; faction='sirius'; actor=0; action='hold' }
    )
    for ($i=0; $i -lt $case.amounts.Count; ++$i) {
        $damageTick = if ($case.id -eq 'injured_walk') { 1 } else { 6 + 6 * $i }
        $action = @{ tick=$damageTick; faction='iridian'; actor=0
            action='damage'; amount=$case.amounts[$i] }
        if ($case.part) { $action['body_part'] = $case.part }
        $actions += $action
    }
    if ($case.id -in @('control_walk', 'injured_walk')) {
        $actions += @{tick=2; faction='iridian'; actor=0; action='walk_to'; position=@(-4.0, 3.05, -9.0)}
    }
    $scriptPath = Join-Path $OutputDirectory ($case.id + '-actions.json')
    Write-Json $scriptPath $actions
    $caseScenePath = $scenePath
    if ($case.id -eq 'saved_left_leg') {
        $savedScene = ConvertTo-Json -InputObject $arena -Depth 100 | ConvertFrom-Json
        $savedSubject = $savedScene.objects | Where-Object object_name -eq 'Iridian Arena NPC'
        $savedSubject | Add-Member -NotePropertyName body_damage -NotePropertyValue @{left_leg=31.0} -Force
        $caseScenePath = Join-Path $OutputDirectory 'saved-injury-scene.json'
        Write-Json $caseScenePath $savedScene
    }
    $scenarios += @{
        id=$case.id; scene=$caseScenePath; iridian=1; sirius=1; ticks=30; hz=60
        layout='authored'; knowledge='unaware'; profile='authored'; script=$scriptPath
    }
}
$scenarioPath = Join-Path $OutputDirectory 'body-damage-cases.json'
Write-Json $scenarioPath $scenarios
$resultDirectory = Join-Path $OutputDirectory 'runs'
& (Join-Path $project 'scripts/test_npc_battles.ps1') -Executable $Executable `
    -ScenarioFile $scenarioPath -OutputDirectory $resultDirectory -Seed 73 -VerifyReplay `
    -TimeoutSeconds $TimeoutSeconds

$verified = @()
foreach ($case in $cases) {
    $reportPath = Join-Path $resultDirectory ($case.id + '-73.json')
    $report = Get-Content -LiteralPath $reportPath -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($report.frames -ne 30 -or $report.dropped_events -ne 0 -or
        @($report.script_actions | Where-Object { !$_.accepted }).Count -ne 0) {
        throw "$($case.id) did not exercise all accepted damage commands."
    }
    $subjectReport = @($report.actors | Where-Object faction -eq 'iridian')
    if ($subjectReport.Count -ne 1) { throw "$($case.id) changed the expected actor roster." }
    $actor = $subjectReport[0]
    if ([Math]::Abs($actor.final_health - $case.expectedHealth) -gt 0.001) {
        throw "$($case.id) applied health damage incorrectly: $($actor.final_health)."
    }
    if ($null -eq $actor.body_damage -or $null -eq $actor.body_effects) {
        throw "$($case.id) is missing localized damage telemetry."
    }
    foreach ($part in $parts) {
        $value = $actor.body_damage.PSObject.Properties[$part]
        $expected = if ($part -eq $case.expectedPart) { $case.expectedDamage } else { 0.0 }
        if ($null -eq $value -or [Math]::Abs($value.Value - $expected) -gt 0.001) {
            throw "$($case.id) changed the wrong pool or failed accumulation for $part."
        }
    }
    if ($actor.alive -ne ($case.expectedHealth -gt 0.0)) {
        throw "$($case.id) has inconsistent death state."
    }
    if ($actor.metrics.shots -ne 0) { throw "$($case.id) fired during the controlled fixture." }
    $effects = $actor.body_effects
    if ($case.expectedPart -in @('left_leg', 'right_leg')) {
        if ($effects.movement_scale -ge 1.0 -or $effects.sprint_allowed) {
            throw "$($case.id) leg injury did not impair movement and sprint."
        }
    }
    if ($case.expectedPart -in @('left_arm', 'right_arm')) {
        if ($effects.aim_delay_scale -le 1.0) {
            throw "$($case.id) arm injury did not increase aim delay."
        }
    }
    if ($case.expectedPart -in @('head', 'torso') -and !$effects.needs_protection) {
        throw "$($case.id) core injury did not request protection."
    }
    if ($case.id -eq 'intact' -and
        ([Math]::Abs($effects.movement_scale - 1.0) -gt 0.001 -or
         [Math]::Abs($effects.aim_delay_scale - 1.0) -gt 0.001 -or !$effects.sprint_allowed)) {
        throw 'The intact character lost its original movement or aim settings.'
    }
    $verified += [ordered]@{
        case=$case.id; entity=$actor.entity; final_health=$actor.final_health
        body_damage=$actor.body_damage; body_effects=$effects; report=$reportPath
        distance_travelled=$actor.metrics.distance_travelled; final_position=$actor.final_position
    }
    Write-Output "PASS: $($case.id) localized damage, health accounting and gameplay effects."
}
$controlWalk = $verified | Where-Object case -eq 'control_walk'
$injuredWalk = $verified | Where-Object case -eq 'injured_walk'
if ($controlWalk.distance_travelled -lt 0.3 -or $injuredWalk.distance_travelled -lt 0.1 -or
    $injuredWalk.distance_travelled -ge $controlWalk.distance_travelled * 0.90) {
    throw 'The injured actor did not physically travel less on the same walk command.'
}
Write-Output 'PASS: leg impairment reduced actual displacement through StateSystem and the controller.'
Write-Json (Join-Path $OutputDirectory 'summary.json') ([ordered]@{
    executable=$Executable; executable_sha256=(Get-FileHash -LiteralPath $Executable).Hash
    seed=73; replay_verified=$true; runs=$verified
})
