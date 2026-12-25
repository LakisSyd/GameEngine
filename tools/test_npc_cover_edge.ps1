[CmdletBinding()]
param(
    [string]$Exe,
    [Parameter(Mandatory = $true)][string]$Output,
    [ValidateRange(1, 600)][int]$TimeoutSeconds = 90
)

$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
if (!$Exe) {
    # Building the solution and building the project use different output roots.
    $candidates = @(
        (Join-Path $project 'x64/Debug/DX_FrameWork.exe')
        (Join-Path (Split-Path -Parent $project) 'x64/Debug/DX_FrameWork.exe')
    ) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } |
        ForEach-Object { Get-Item -LiteralPath $_ } |
        Sort-Object LastWriteTimeUtc -Descending
    if (!$candidates) { throw 'No Debug executable found. Build the solution or pass -Exe.' }
    $Exe = @($candidates)[0].FullName
}
$Exe = (Resolve-Path -LiteralPath $Exe).Path
$null = New-Item -ItemType Directory -Path $Output -Force
$Output = (Resolve-Path -LiteralPath $Output).Path
if (@(Get-ChildItem -LiteralPath $Output -Force).Count -ne 0) {
    throw "Use an empty output directory so previous evidence is preserved: $Output"
}

function Copy-Record($Value) {
    ConvertTo-Json -InputObject $Value -Depth 100 | ConvertFrom-Json
}
function Write-Json([string]$Path, $Value) {
    $json = ConvertTo-Json -InputObject $Value -Depth 100
    [IO.File]::WriteAllText($Path, $json, [Text.UTF8Encoding]::new($false))
}
function Set-Field($Record, [string]$Name, $Value) {
    $Record | Add-Member -NotePropertyName $Name -NotePropertyValue $Value -Force
}

$arena = Get-Content -LiteralPath (Join-Path $project 'levels/CombatTrainingGround.json') -Raw |
    ConvertFrom-Json
function Get-Record([scriptblock]$Condition, [string]$Name) {
    $records = @($arena.objects | Where-Object $Condition)
    if ($records.Count -ne 1) { throw "Expected exactly one $Name in levels/CombatTrainingGround.json." }
    Copy-Record $records[0]
}

$floor = Get-Record { $_.object_name -eq 'Combat Arena Floor' } 'arena floor'
$wall = Get-Record { $_.object_name -eq 'Central High Wall' } 'central wall'
$defender = Get-Record { $_.object_name -eq 'Iridian Arena NPC' } 'Iridian defender'
$threat = Get-Record { $_.object_name -eq 'Sirius Arena NPC' } 'Sirius observer'
$marginal = Get-Record { $_.has_npc_cover_point -and $_.entity_id -eq 100 } 'cover marker 100'
$safe = Copy-Record $marginal
$defenderWeapon = Get-Record { $_.entity_id -eq $defender.equipped_weapon } 'defender weapon'
$threatWeapon = Get-Record { $_.entity_id -eq $threat.equipped_weapon } 'observer weapon'

# This geometry reproduces the original edge regression. Both markers lead
# to the same peek point, but the nearer marker only hides the body's centre.
$floor.position = @{ x = 0.0; y = 2.0; z = 0.0 }
$floor.scale = @{ x = 5.5; y = 1.0; z = 5.5 }
$wall.position = @{ x = 0.0; y = 3.9; z = 0.0 }
$wall.scale = @{ x = 3.6; y = 1.9; z = 0.7 }
$defender.position = @{ x = 5.5; y = 3.05; z = -1.5 }
$defender.rotation = @{ x = 0.0; y = 2.875340604438868; z = 0.0 }
$threat.position = @{ x = 4.0; y = 3.05; z = 4.0 }
$threat.rotation = @{ x = 0.0; y = -0.26625204915092526; z = 0.0 }
foreach ($actor in @($defender, $threat)) {
    Set-Field $actor 'npc_combat_wander_until_contact' $false
    Set-Field $actor 'npc_patrol_enabled' $false
    Set-Field $actor 'npc_module_perception' $true
    Set-Field $actor 'npc_module_automatic_tactics' $true
    foreach ($module in @('stationary_fire', 'moving_fire', 'search', 'peek_cycle',
        'cover_reposition', 'dynamic_cover', 'incoming_fire_reaction', 'squad_tactics')) {
        Set-Field $actor ("npc_module_$module") $false
    }
}
foreach ($module in @('engagement', 'pursuit', 'cover_selection')) {
    Set-Field $defender ("npc_module_$module") $true
    Set-Field $threat ("npc_module_$module") $false
}
Set-Field $defender 'npc_tactical_selected_style' 3
Set-Field $threat 'npc_tactical_selected_style' 1
$marginal.object_name = 'QA marginal marker'
$marginal.position = @{ x = 3.38; y = 3.05; z = -2.0 }
$marginal.npc_cover_peek_offset = @(1.42, 0.0, 0.0)
$safe.id = $safe.entity_id = 202
$safe.object_name = 'QA deep marker'
$safe.position = @{ x = 2.5; y = 3.05; z = -2.0 }
$safe.npc_cover_peek_offset = @(2.3, 0.0, 0.0)
foreach ($marker in @($marginal, $safe)) {
    Set-Field $marker 'npc_cover_enabled' $true
    Set-Field $marker 'npc_cover_crouched' $false
    Set-Field $marker 'npc_cover_allow_opposite_peek' $false
    Set-Field $marker 'npc_cover_protection_height' 1.65
}
$arena.objects = @($floor, $wall, $defender, $threat, $marginal, $safe,
    $defenderWeapon, $threatWeapon)
$actions = @(
    @{ tick = 180; faction = 'sirius'; actor = 0; action = 'move'; position = @(4.6, 3.05, 4.0) }
)
$actionsPath = Join-Path $Output 'edge-actions.json'
Write-Json $actionsPath $actions

function Invoke-CoverCase([string]$Name, [double]$ArrivalDistance, [int]$Ticks) {
    Set-Field $defender 'npc_arrival_distance' $ArrivalDistance
    $scenePath = Join-Path $Output "$Name-scene.json"
    $reportPath = Join-Path $Output "$Name-report.json"
    Write-Json $scenePath $arena
    $processOptions = @{
        FilePath = $Exe
        WorkingDirectory = $project
        ArgumentList = @(
            '--npc-qa', '--ticks', "$Ticks", '--hz', '60', '--seed', '73'
            '--layout', 'authored', '--profile', 'authored'
            '--scene', ('"' + $scenePath + '"')
            '--script', ('"' + $actionsPath + '"'), '--report', ('"' + $reportPath + '"')
        )
        PassThru = $true
        WindowStyle = 'Hidden'
        RedirectStandardOutput = Join-Path $Output "$Name.stdout.txt"
        RedirectStandardError = Join-Path $Output "$Name.stderr.txt"
    }
    $process = Start-Process @processOptions
    try {
        if (!$process.WaitForExit($TimeoutSeconds * 1000)) {
            $process.Kill()
            throw "$Name timed out. Logs at $Output"
        }
        if ($process.ExitCode -ne 0 -or !(Test-Path -LiteralPath $reportPath)) {
            $detail = (Get-Content -LiteralPath $processOptions.RedirectStandardError -Tail 8) -join ' '
            throw "$Name failed ($($process.ExitCode)). $detail"
        }
    } finally {
        $process.Dispose()
    }
    $report = Get-Content -LiteralPath $reportPath -Raw | ConvertFrom-Json
    if ($report.version -ne 1 -or $report.frames -ne $Ticks -or $report.dropped_events -ne 0 -or
        @($report.script_actions).Count -ne 1 -or !$report.script_actions[0].accepted -or
        $report.script_actions[0].tick -ne 180) {
        throw "$Name did not complete the requested scenario with a complete trace: $reportPath"
    }
    $defenders = @($report.actors | Where-Object faction -eq 'iridian')
    $observers = @($report.actors | Where-Object faction -eq 'sirius')
    if (@($report.actors).Count -ne 2 -or $defenders.Count -ne 1 -or $observers.Count -ne 1 -or
        !$defenders[0].alive -or !$observers[0].alive) {
        throw "$Name changed the expected two-actor roster: $reportPath"
    }
    $actor = $defenders[0]
    $observer = $observers[0]
    $assigned = @($report.events | Where-Object {
        $_.npc -eq $actor.entity -and $_.kind -eq 'cover_assigned'
    })
    $arrivals = @($report.events | Where-Object {
        $_.npc -eq $actor.entity -and $_.kind -eq 'state_changed' -and $_.to -eq 'In cover'
    })
    # Compare coordinates, not runtime entity IDs, which are assigned on loading.
    if ($assigned.Count -eq 0 -or @($assigned | Where-Object {
        [Math]::Abs($_.position[0] - 2.5) -gt 0.15 -or
        [Math]::Abs($_.position[2] + 2.0) -gt 0.15
    }).Count -ne 0) {
        throw "$Name did not reject the marginal marker in favour of deep cover: $reportPath"
    }
    if ($arrivals.Count -eq 0 -or $arrivals[0].frame -ge 180 -or $actor.final_state -ne 'In cover') {
        throw "$Name did not arrive before the reveal and remain in cover: $reportPath"
    }
    $contacts = @($report.events | Where-Object {
        $_.npc -eq $observer.entity -and $_.kind -eq 'contact_changed'
    })
    $initialSight = @($contacts | Where-Object { $_.visible -and $_.frame -lt $arrivals[0].frame })
    $beforeReveal = @($contacts | Where-Object frame -lt 180)
    $afterRevealSight = @($contacts | Where-Object { $_.visible -and $_.frame -ge 180 })
    if ($initialSight.Count -eq 0 -or $beforeReveal.Count -eq 0 -or
        $beforeReveal[-1].visible -or $afterRevealSight.Count -ne 0) {
        throw "$Name did not hide the defender through the observer's 60 cm shift: $reportPath"
    }
    $destination = $assigned[-1].position
    $dx = $actor.final_position[0] - $destination[0]
    $dz = $actor.final_position[2] - $destination[2]
    $stoppingError = [Math]::Sqrt($dx * $dx + $dz * $dz)
    # Covers require a tighter stop than the ordinary 0.45 m navigation radius.
    if ($stoppingError -gt 0.20) {
        throw "$Name stopped $stoppingError m from the validated cover position: $reportPath"
    }
    [Console]::WriteLine("PASS: $Name selects deep cover, stops within 20 cm and stays hidden after reveal")
    [pscustomobject]@{
        case = $Name
        report = $reportPath
        scene_sha256 = (Get-FileHash -LiteralPath $scenePath -Algorithm SHA256).Hash
        frames = $report.frames
        arrival_frame = $arrivals[0].frame
        final_position = $actor.final_position
        stopping_error_metres = $stoppingError
        observer_reacquisitions_after_shift = $afterRevealSight.Count
    }
}

$results = @(
    (Invoke-CoverCase 'edge' 0.10 300)
    (Invoke-CoverCase 'arrival' 0.45 185)
)
Write-Json (Join-Path $Output 'summary.json') ([ordered]@{
    executable = $Exe
    executable_sha256 = (Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash
    seed = 73
    hz = 60
    runs = $results
})
[Console]::WriteLine("Reports at $Output")
