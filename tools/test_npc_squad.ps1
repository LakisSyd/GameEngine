[CmdletBinding()]
param(
    [string]$Executable,
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [string]$BaselineExecutable,
    [switch]$CaptionsOnly,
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
$null = New-Item -ItemType Directory -Force -Path $OutputDirectory
$OutputDirectory = (Resolve-Path -LiteralPath $OutputDirectory).Path
if (Get-ChildItem -LiteralPath $OutputDirectory -Force | Select-Object -First 1) {
    throw "Use an empty output directory: $OutputDirectory"
}
function Write-Json([string]$Path, $Value) {
    [IO.File]::WriteAllText($Path, (ConvertTo-Json -InputObject $Value -Depth 100 -Compress),
        [Text.UTF8Encoding]::new($false))
}
function Read-Json([string]$Path) {
    Get-Content -LiteralPath $Path -Raw -Encoding UTF8 | ConvertFrom-Json
}
function Copy-Record($Record) {
    ConvertTo-Json -InputObject $Record -Depth 100 -Compress | ConvertFrom-Json
}
$arena = Read-Json (Join-Path $project 'levels/CombatTrainingGround.json')
$floor = $arena.objects | Where-Object object_name -eq 'Combat Arena Floor'
$iridian = $arena.objects | Where-Object object_name -eq 'Iridian Arena NPC'
$sirius = $arena.objects | Where-Object object_name -eq 'Sirius Arena NPC'
$rifle = $arena.objects | Where-Object entity_id -eq $iridian.equipped_weapon
if (!$floor -or !$iridian -or !$sirius -or !$rifle) { throw 'Missing arena fixture records.' }

# Six allies deliberately differ in just the inputs a squad is allowed to use:
# three available members, a different group, a disabled module, a manual order.
# A singleton on the opposite faction uses the SAME numerical squad ID.
function Write-Scene([string]$Name, [bool]$CanTurn, [bool]$GroupEnabled, [bool]$Captions = $false) {
    $objects = @($floor)
    for ($i = 0; $i -le 6; $i++) {
        $actor = if ($i -eq 6) { Copy-Record $sirius } else { Copy-Record $iridian }
        $weapon = Copy-Record $rifle
        $actor.id = $actor.entity_id = 310 + $i
        $weapon.id = $weapon.entity_id = 410 + $i
        $weapon.weapon_owner = $actor.entity_id
        $actor.equipped_weapon = $actor.inventory_slots[0] = $weapon.entity_id
        $actor.object_name = "Squad QA actor $i"
        $actor.npc_squad_id = if ($i -eq 3) { 9 } else { 7 }
        $actor.npc_module_squad_tactics = $GroupEnabled -and $i -ne 4
        $actor | Add-Member -NotePropertyName npc_module_squad_radio -NotePropertyValue $Captions -Force
        $actor.npc_module_perception = $i -eq 0 -or ($i -eq 1 -and $CanTurn)
        $actor.npc_combat_wander_until_contact = $false
        $actor.npc_patrol_enabled = $false
        foreach ($module in @('engagement', 'pursuit', 'stationary_fire', 'moving_fire',
            'search', 'automatic_tactics', 'cover_selection', 'peek_cycle', 'cover_reposition',
            'dynamic_cover', 'incoming_fire_reaction')) {
            $actor.("npc_module_" + $module) = $false
        }
        $actor.position = @{x=(4.5 - 2.0 * $i); y=3.05; z=-4.0}
        $actor.rotation = @{x=0; y=0; z=0}
        if ($i -eq 0) { $actor.rotation.y = 3.2813011 }
        if ($i -eq 1) { $actor.npc_combat_field_of_view = 70.0 }
        if ($i -eq 6) { $actor.position = @{x=5.4; y=3.05; z=2.4} }
        $objects += @($actor, $weapon)
    }
    $scene = Copy-Record $arena
    $scene.objects = $objects
    $path = Join-Path $OutputDirectory "$Name-scene.json"
    Write-Json $path $scene
    $path
}
$radio = Write-Scene 'radio' $false $true
$turn = Write-Scene 'turn' $true $true
$captioned = Write-Scene 'turn_captions' $true $true $true
$solo = Write-Scene 'control' $true $false
$hold = @{tick=1; faction='iridian'; actor=5; action='hold'}
$holdPath = Join-Path $OutputDirectory 'manual-order.json'
$lossPath = Join-Path $OutputDirectory 'loss-of-observer.json'
Write-Json $holdPath @($hold)
Write-Json $lossPath @($hold, @{tick=30; faction='iridian'; actor=0; action='damage'; amount=120})
$cases = foreach ($case in @(
    @{name='radio'; scene=$radio; ticks=12; script=$holdPath},
    @{name='handoff'; scene=$radio; ticks=260; script=$lossPath},
    @{name='turn'; scene=$turn; ticks=140; script=$holdPath},
    @{name='turn_captions'; scene=$captioned; ticks=140; script=$holdPath},
    @{name='control'; scene=$solo; ticks=140; script=$holdPath}
)) {
    @{id=$case.name; scene=$case.scene; iridian=6; sirius=1; ticks=$case.ticks; hz=60;
      layout='authored'; knowledge='unaware'; profile='authored'; script=$case.script}
}
$casePath = Join-Path $OutputDirectory 'scenarios.json'
if ($CaptionsOnly) {
    $cases = @($cases | Where-Object { $_.id -in @('turn', 'turn_captions') })
}
Write-Json $casePath $cases
$runner = Join-Path $project 'scripts/test_npc_battles.ps1'
$parameters = @{ScenarioFile=$casePath; Seed=@(73); VerifyReplay=$true; TimeoutSeconds=$TimeoutSeconds}
if ($BaselineExecutable) {
    $before = Join-Path $OutputDirectory 'before'
    & $runner @parameters -Executable $BaselineExecutable -OutputDirectory $before
    $parameters.CompareTo = $before
}
$after = Join-Path $OutputDirectory 'runs'
& $runner @parameters -Executable $Executable -OutputDirectory $after

function Check([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw "Squad regression: $Message. Reports: $after" }
}
function Assert-NoPersonalContact($Actor) {
    Check ($null -eq $Actor.personal_contact.target -and !$Actor.personal_contact.visible -and
        !$Actor.personal_contact.has_last_known_position -and $Actor.metrics.contact_acquisitions -eq 0 -and
        $Actor.metrics.shots -eq 0) "NPC $($Actor.entity) gained personal contact from a squad message"
}
$summary = [ordered]@{}
foreach ($case in $cases) {
    $report = Read-Json (Join-Path $after "$($case.id)-73.json")
    $allies = @($report.actors | Where-Object faction -eq 'iridian' | Sort-Object entity)
    $enemy = @($report.actors | Where-Object faction -eq 'sirius')
    Check ($allies.Count -eq 6 -and $enemy.Count -eq 1 -and $report.dropped_events -eq 0) 'Incomplete event trace or roster'
    Check (@($report.script_actions | Where-Object { !$_.accepted }).Count -eq 0) 'Rejected scripted setup'
    $hints = @($report.events | Where-Object { $_.decision -eq 'squad_hint' -and $_.chosen -eq 'received' })
    $roles = @($report.events | Where-Object decision -eq 'squad_role')
    $lines = @($report.events | Where-Object decision -eq 'squad_radio')
    if ($case.id -ne 'turn_captions') {
        Check ($lines.Count -eq 0) 'Squad radio emitted dialogue while captions were disabled'
    }
    $ignored = @($allies[3].entity, $allies[4].entity, $allies[5].entity, $enemy[0].entity)
    Check (@($hints + $roles + $lines | Where-Object { $_.npc -in $ignored }).Count -eq 0) 'Role or message leaked across group, faction, module or manual order'
    foreach ($actor in @($allies[3], $allies[4], $allies[5], $enemy[0])) {
        Check ($actor.squad.role -eq 'none' -and $null -eq $actor.squad.hint_source -and
            $null -eq $actor.squad.buddy) 'Excluded member has stale group state'
    }
    $summary[$case.id] = [ordered]@{ roles=$roles.Count; messages=$hints.Count }
    switch ($case.id) {
        'radio' {
            Check ($allies[0].personal_contact.visible -and $allies[0].squad.role -eq 'suppressor' -and
                $allies[1].squad.role -eq 'flanker' -and $allies[2].squad.role -eq 'flanker') 'Expected one stable suppressor and two flankers'
            Check ($allies[0].squad.buddy -eq $allies[1].entity -and $allies[1].squad.buddy -eq $allies[0].entity -and
                $allies[2].squad.buddy -eq $allies[0].entity) 'Partners do not match the current roster'
            foreach ($actor in @($allies[1], $allies[2])) {
                Check ($actor.squad.hint_source -eq $allies[0].entity -and
                    $actor.squad.hint_seconds_remaining -gt 0 -and $actor.squad.hint_seconds_remaining -le 3.0 -and
                    [Math]::Abs($actor.squad.hint_position[0] - 5.4) -lt 0.15 -and
                    [Math]::Abs($actor.squad.hint_position[2] - 2.4) -lt 0.15) 'Missing or incorrect dated observation'
                Assert-NoPersonalContact $actor
            }
        }
        'handoff' {
            $promotions = @($roles | Where-Object { $_.npc -eq $allies[1].entity -and $_.chosen -eq 'suppressor' })
            $expiry = @($report.events | Where-Object { $_.decision -eq 'squad_hint' -and
                $_.chosen -eq 'expired' -and $_.npc -in @($allies[1].entity, $allies[2].entity) })
            Check (!$allies[0].alive -and $promotions.Count -eq 1 -and $promotions[0].frame -ge 30 -and
                $allies[1].squad.role -eq 'suppressor' -and $allies[2].squad.role -eq 'flanker') 'Missing role handoff after the observer left'
            Check ($expiry.Count -eq 2) 'Old observation did not expire on both members'
            foreach ($actor in @($allies[1], $allies[2])) {
                Assert-NoPersonalContact $actor
                $lastHint = @($hints | Where-Object npc -eq $actor.entity)
                $expired = @($expiry | Where-Object npc -eq $actor.entity)
                Check ($lastHint.Count -gt 0 -and $lastHint[-1].frame -lt 30 -and $expired.Count -eq 1 -and
                    ($expired[0].frame - $lastHint[-1].frame) -in 180..182) 'Message was refreshed without an eyewitness or did not last three simulation seconds'
                Check ($null -eq $actor.squad.hint_source -and $actor.squad.hint_seconds_remaining -eq 0) 'Expired message remains active'
            }
            $summary[$case.id].promotion_frame = $promotions[0].frame
            $summary[$case.id].expiry_frames = @($expiry.frame)
        }
        'turn' {
            $hint = @($hints | Where-Object npc -eq $allies[1].entity)
            $contact = @($report.events | Where-Object { $_.npc -eq $allies[1].entity -and
                $_.kind -eq 'contact_changed' -and $_.visible })
            Check ($hint.Count -ge 1 -and $contact.Count -ge 1 -and $hint[0].frame -lt $contact[0].frame) 'Receiver never confirmed the report with its own vision after turning'
            $summary[$case.id].hint_frame = $hint[0].frame
            $summary[$case.id].personal_contact_frame = $contact[0].frame
        }
        'turn_captions' {
            $recipient = $allies[1].entity
            $accept = @($lines | Where-Object { $_.npc -eq $recipient -and $_.chosen -eq 'acknowledge' })
            $confirm = @($lines | Where-Object { $_.npc -eq $recipient -and $_.chosen -eq 'visual_contact' })
            $hint = @($hints | Where-Object npc -eq $recipient)
            $seen = @($report.events | Where-Object { $_.npc -eq $recipient -and
                $_.kind -eq 'contact_changed' -and $_.visible })
            Check ($accept.Count -eq 1 -and $hint.Count -ge 1 -and $accept[0].frame -eq $hint[0].frame) 'A new report should produce one acknowledgement'
            Check ($confirm.Count -eq 1 -and $seen.Count -ge 1 -and $confirm[0].frame -eq $seen[0].frame -and
                $confirm[0].frame -gt $accept[0].frame) 'Receiver did not confirm the report on acquiring personal sight'
            Check (@($hints | Where-Object npc -eq $allies[2].entity).Count -gt 0 -and
                @($lines | Where-Object npc -eq $allies[2].entity).Count -eq 0) 'An additional listener should get the hint without joining the named pair dialogue'

            # Run the same actors, seed and script with only the captions switched off.
            # Remove dialogue from the trace and compare each remaining game event in order.
            $quiet = Read-Json (Join-Path $after 'turn-73.json')
            $gameEvents = @($report.events | Where-Object { $_.decision -ne 'squad_radio' })
            Check ((ConvertTo-Json -InputObject $gameEvents -Depth 30 -Compress) -ceq
                (ConvertTo-Json -InputObject $quiet.events -Depth 30 -Compress)) 'Captions changed the underlying game event timeline'
            Check ((ConvertTo-Json -InputObject $report.metrics -Depth 30 -Compress) -ceq
                (ConvertTo-Json -InputObject $quiet.metrics -Depth 30 -Compress)) 'The captions toggle changed simulation metrics'
            $summary[$case.id].acknowledgement_frame = $accept[0].frame
            $summary[$case.id].visual_confirmation_frame = $confirm[0].frame
            $summary[$case.id].gameplay_events_match = $true
        }
        'control' {
            Assert-NoPersonalContact $allies[1]
            Check ($hints.Count -eq 0 -and $roles.Count -eq 0) 'Disabling squads left group behavior active'
        }
    }
}
Write-Json (Join-Path $OutputDirectory 'summary.json') $summary
Write-Output "PASS: all $($cases.Count) selected squad cases and their exact replays matched."
