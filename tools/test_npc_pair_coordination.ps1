[CmdletBinding()]
param(
    [string]$Executable,
    [string]$BaselineExecutable,
    [switch]$IncludeBattles,
    [Parameter(Mandatory)][string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
if (!$Executable) { $Executable = Join-Path (Split-Path -Parent $project) 'x64/Debug/DX_FrameWork.exe' }
$null = New-Item -ItemType Directory -Force -Path $OutputDirectory
$OutputDirectory = (Resolve-Path -LiteralPath $OutputDirectory).Path
if (Get-ChildItem -LiteralPath $OutputDirectory -Force | Select-Object -First 1) {
    throw "Use an empty output directory: $OutputDirectory"
}
function Write-Json([string]$Path, $Value) {
    [IO.File]::WriteAllText($Path, (ConvertTo-Json -InputObject $Value -Depth 100 -Compress),
        [Text.UTF8Encoding]::new($false))
}
function Clone($Value) { ConvertTo-Json -InputObject $Value -Depth 100 | ConvertFrom-Json }
function Check([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw "$Message. Reports: $OutputDirectory" }
}
$template = Join-Path $OutputDirectory 'template.json'
& (Join-Path $project 'scripts/build_npc_cover_fixture.ps1') -Scene (Join-Path $project 'levels/CombatTrainingGround.json') -Output $template
$cases = foreach ($id in @('pair_left', 'pair_right', 'solo_left', 'solo_right',
        'recent', 'recent_other', 'expired', 'unknown')) {
    $scene = Get-Content -LiteralPath $template -Raw -Encoding UTF8 | ConvertFrom-Json
    $support = $scene.objects | Where-Object object_name -eq 'Iridian Arena NPC'
    $subject = $scene.objects | Where-Object object_name -eq 'Iridian Arena NPC (cover fixture ally)'
    $target = $scene.objects | Where-Object object_name -eq 'Sirius Arena NPC'
    $targetGun = $scene.objects | Where-Object entity_id -eq $target.equipped_weapon
    $markers = @($scene.objects | Where-Object has_npc_cover_point | Sort-Object entity_id)
    Check ($subject -and $support -and $targetGun -and $markers.Count -eq 2) 'Invalid arena template'

    # Keep exactly two armed actors per faction. The extra Sirius actor is out of
    # the subject's sight range and cannot supply another contact or reserve a marker.
    $other = Clone $target
    $otherGun = Clone $targetGun
    $other.id = $other.entity_id = 350
    $otherGun.id = $otherGun.entity_id = 351
    $otherGun.weapon_owner = $other.entity_id
    $other.equipped_weapon = $other.inventory_slots[0] = $otherGun.entity_id
    $other.object_name = 'QA second Sirius NPC'
    $other.position = @{x=-18.0;y=3.05;z=-18.0}
    $scene.objects += @($other,$otherGun)
    foreach ($npc in @($support,$subject,$target,$other)) {
        $acts = $npc.entity_id -eq $subject.entity_id
        $npc.npc_squad_id = 4
        $npc.npc_module_squad_tactics = $id -like 'pair_*'
        $npc.npc_module_cover_selection = $npc.npc_module_perception = $acts
        $npc.npc_module_pursuit = $npc.npc_module_engagement = $acts
        $npc.npc_module_stationary_fire = $npc.npc_module_moving_fire = $false
        $npc.npc_module_dynamic_cover = $npc.npc_module_peek_cycle = $false
        $npc.npc_combat_wander_until_contact = $npc.npc_patrol_enabled = $false
        $npc.npc_combat_see_range = 15.0
    }
    $support.position = @{x=10.5;y=3.05;z=-3.5}
    $subject.position = @{x=0.12;y=3.05;z=-4.0}
    $target.position = @{x=0.0;y=3.05;z=4.0}
    # The slight positive X offset breaks ties in the individual score.
    for ($i=0; $i -lt 2; $i++) {
        $sign = 2 * $i - 1
        $markers[$i].position = @{x=(2.0 * $sign);y=3.05;z=-2.0}
        $markers[$i].npc_cover_peek_offset = @((5.0*$sign),0.0,0.0)
        $markers[$i].npc_cover_allow_opposite_peek = $false
    }
    $scenario = [ordered]@{id=$id; scene=(Join-Path $OutputDirectory "$id-scene.json"); iridian=2;
        sirius=2; ticks=12; hz=60; layout='authored'; knowledge='contact'; profile='authored'}
    if ($id -match '_(left|right)$') {
        if ($id -like '*_left') { $support.position.x = -10.5 }
    } else {
        # First obtain an actual sight ray near the right opening. At tick 6 the
        # two actors move behind opposite sides of the wall. A normal injury
        # triggers the subject's first cover query either immediately or after
        # its short recheck window expires. No test writes AI memory directly.
        $scenario.knowledge = 'unaware'
        $subject.npc_tactical_selected_style = 1
        $subject.npc_tactical_preferred_range = 3.0
        $subject.npc_module_search = $true
        $subject.npc_module_incoming_fire_reaction = $true
        $subject.npc_speed = $subject.npc_run_speed = 0.05
        $subject.npc_allow_running = $false
        $subject.position = @{x=5.5;y=3.05;z=-1.5}
        $subject.rotation.y = 2.88
        $target.position = @{x=4.7;y=3.05;z=1.5}
        if ($id -eq 'unknown') { $target.position.x = 0.0; $subject.position.x = 0.2 }
        $markers[0].position = @{x=-2.0;y=3.05;z=-2.0}
        $markers[0].npc_cover_peek_offset = @(-4.0,0.0,4.0)
        $markers[1].position = @{x=2.0;y=3.05;z=-2.0}
        $markers[1].npc_cover_peek_offset = @(2.8,0.0,2.9)
        $injuryTick = if ($id -eq 'expired') { 100 } else { 8 }
        $hiddenX = if ($id -eq 'recent_other') { -1.2 } else { 0.0 }
        $actions = @(
            @{tick=1;faction='sirius';actor=0;action='hold'},
            @{tick=6;faction='sirius';actor=0;action='move';position=@($hiddenX,3.05,3.2)},
            @{tick=6;faction='iridian';actor=1;action='move';position=@(0.7,3.05,-3.0)},
            @{tick=$injuryTick;faction='iridian';actor=1;action='damage';amount=32;body_part='torso'}
        )
        $scenario.ticks = $injuryTick+8
        $scenario.script = Join-Path $OutputDirectory "$id-actions.json"
        Write-Json $scenario.script $actions
    }
    Write-Json $scenario.scene $scene
    $scenario
}
$casesPath = Join-Path $OutputDirectory 'cases.json'
Write-Json $casesPath $cases
$runner = Join-Path $project 'scripts/test_npc_battles.ps1'
$params = @{ScenarioFile=$casesPath; Seed=@(73); VerifyReplay=$true}
if ($BaselineExecutable) {
    $before = Join-Path $OutputDirectory 'before'
    & $runner @params -Executable $BaselineExecutable -OutputDirectory $before
    $params.CompareTo = $before
}
$after = Join-Path $OutputDirectory 'runs'
& $runner @params -Executable $Executable -OutputDirectory $after

$choices = [ordered]@{}
foreach ($c in $cases) {
    $r = Get-Content -LiteralPath (Join-Path $after "$($c.id)-73.json") -Raw -Encoding UTF8 | ConvertFrom-Json
    $allies = @($r.actors | Where-Object faction -eq 'iridian' | Sort-Object entity)
    Check ($allies.Count -eq 2 -and $r.metrics.actors -eq 4 -and $r.dropped_events -eq 0) "Incomplete trace for $($c.id)"
    Check (@($r.script_actions | Where-Object { !$_.accepted }).Count -eq 0) "A setup action was rejected in $($c.id)"
    $events = @($r.events | Where-Object npc -eq $allies[1].entity)
    $assigned = @($events | Where-Object kind -eq 'cover_assigned')
    $seen = @($events | Where-Object { $_.kind -eq 'contact_changed' -and $_.visible })
    if ($c.id -eq 'unknown') {
        Check ($seen.Count -eq 0 -and $assigned.Count -eq 0) 'Hidden actor revealed a contact without a sight ray'
        continue
    }
    Check ($assigned.Count -gt 0) "Missing cover assignment for $($c.id)"
    $first = $assigned[0]
    $choices[$c.id] = [ordered]@{x=$first.position[0];frame=$first.frame;role=$allies[1].squad.role;
        routes_rejected_for_contact=$first.routes_rejected_for_contact}
    if ($c.script) {
        $lost = @($events | Where-Object { $_.kind -eq 'contact_changed' -and !$_.visible -and $_.frame -eq 6 })
        $requestTick = if ($c.id -eq 'expired') { 101 } else { 9 }
        Check ($seen.Count -eq 1 -and $seen[0].frame -lt 6 -and $lost.Count -eq 1 -and
            $lost[0].rechecking -and $first.frame -eq $requestTick -and
            [Math]::Abs($lost[0].last_known_position[0] - 4.7) -lt 0.2 -and
            [Math]::Abs($lost[0].last_known_position[2] - 1.5) -lt 0.2) "Unexpected observation or request timing in $($c.id)"
    }
}
Check ($choices.solo_left.x -gt 1.7 -and $choices.solo_right.x -gt 1.7 -and
    $choices.pair_left.x -lt -1.7 -and $choices.pair_right.x -gt 1.7) 'Distant teammate did not influence the paired choice'
Check ($choices.recent.x -lt -1.7 -and $choices.recent_other.x -lt -1.7 -and
    $choices.expired.x -gt 1.7) 'Recent and expired personal memory did not select the expected exits'
Write-Json (Join-Path $OutputDirectory 'summary.json') $choices
Write-Output 'PASS: 2v2 partner spacing, recent and expired corner memory, and unobserved enemy controls.'

if ($IncludeBattles) {
    # Shorter runs stop on the same simulation timeline. This samples physical
    # spacing on both versions, including builds predating squad telemetry.
    $battles = foreach ($tick in @(300,600,900)) {
        foreach ($layout in @('open','occluded')) {
            $knowledge = if ($layout -eq 'open') { 'unaware' } else { 'contact' }
            $id = if ($tick -eq 900) { "pair_$layout" } else { "pair_${layout}_$tick" }
            [ordered]@{id=$id;scene='levels/CombatTrainingGround.json';iridian=2;sirius=2;
                ticks=$tick;hz=60;layout=$layout;knowledge=$knowledge;profile='squad'}
        }
    }
    # This is the same playable arena the editor can load. Wide starting gaps
    # and ordinary sight let the roster exercise exploration before first contact.
    $splitScene = & (Join-Path $project 'scripts/build_npc_pair_arena.ps1') -Output (Join-Path $OutputDirectory 'Foyege_Arena_2v2.json')
    $battles += [ordered]@{id='split_start';scene=$splitScene;iridian=2;sirius=2;
        ticks=1800;hz=60;layout='authored';knowledge='unaware';profile='authored'}
    $pairScene = & (Join-Path $project 'scripts/build_npc_pair_arena.ps1') -PairWander -Output (Join-Path $OutputDirectory 'Foyege_Arena_2v2_pair_wander.json')
    $battles += [ordered]@{id='split_start_pair_wander';scene=$pairScene;iridian=2;sirius=2;
        ticks=1800;hz=60;layout='authored';knowledge='unaware';profile='authored'}
    $battleCases = Join-Path $OutputDirectory 'battle-cases.json'
    Write-Json $battleCases @($battles)
    $battleParams = @{ScenarioFile=$battleCases;Seed=@(11,73);VerifyReplay=$true}
    if ($BaselineExecutable) {
        $before = Join-Path $OutputDirectory 'battles-before'
        & $runner @battleParams -Executable $BaselineExecutable -OutputDirectory $before
        $battleParams.CompareTo = $before
    }
    $battleRuns = Join-Path $OutputDirectory 'battles'
    & $runner @battleParams -Executable $Executable -OutputDirectory $battleRuns
    $folders = @($battleRuns)
    if ($BaselineExecutable) { $folders += $before }
    foreach ($folder in $folders) {
        $rows = foreach ($battle in $battles) {
            foreach ($seed in $battleParams.Seed) {
                $r = Get-Content (Join-Path $folder "$($battle.id)-$seed.json") -Raw -Encoding UTF8 | ConvertFrom-Json
                Check ($r.metrics.actors -eq 4 -and $r.dropped_events -eq 0) "Incomplete battle $($battle.id)"
                foreach ($faction in @('iridian','sirius')) {
                    $members = @($r.actors | Where-Object { $_.faction -eq $faction -and $_.alive })
                    $gap = if ($members.Count -eq 2) {
                        $p = $members[0].final_position
                        $q = $members[1].final_position
                        [Math]::Sqrt([Math]::Pow($p[0]-$q[0],2)+[Math]::Pow($p[2]-$q[2],2))
                    }
                    [ordered]@{case=$battle.id;layout=$battle.layout;seed=$seed;tick=$battle.ticks;faction=$faction;
                        living_members=$members.Count;distance_m=$gap}
                }
            }
        }
        Write-Json (Join-Path $folder 'pair-spacing.json') @($rows)
    }
}
