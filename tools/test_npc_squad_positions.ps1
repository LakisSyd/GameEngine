[CmdletBinding()]
param(
    [string]$Executable,
    [Parameter(Mandatory = $true)][string]$OutputDirectory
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
$template = Join-Path $OutputDirectory 'cover-template.json'
& (Join-Path $project 'scripts/build_npc_cover_fixture.ps1') -Scene (Join-Path $project 'levels/CombatTrainingGround.json') -Output $template
$cases = foreach ($side in @(-1, 1)) {
    foreach ($enabled in @($false, $true)) {
        $scene = Get-Content -LiteralPath $template -Raw -Encoding UTF8 | ConvertFrom-Json
        $support = $scene.objects | Where-Object object_name -eq 'Iridian Arena NPC'
        $subject = $scene.objects | Where-Object object_name -eq 'Iridian Arena NPC (cover fixture ally)'
        $target = $scene.objects | Where-Object object_name -eq 'Sirius Arena NPC'
        $markers = @($scene.objects | Where-Object has_npc_cover_point | Sort-Object entity_id)
        if (!$subject -or !$support -or !$target -or $markers.Count -ne 2) { throw 'Invalid cover fixture.' }
        $target.position = @{x=0.0; y=3.05; z=4.0}
        $support.position = @{x=(2.2 * $side); y=3.05; z=-3.5}
        $subject.position = @{x=0.12; y=3.05; z=-4.0}
        # Both markers require the same protection, valid NavMesh and visible exit.
        # Only the subject can reserve one. Its slight right bias breaks exact score ties.
        for ($i = 0; $i -lt 2; $i++) {
            $sign = 2 * $i - 1
            $markers[$i].position = @{x=(2.0 * $sign); y=3.05; z=-2.0}
            $markers[$i].npc_cover_peek_offset = @((5.0 * $sign), 0.0, 0.0)
            $markers[$i].npc_cover_allow_opposite_peek = $false
        }
        foreach ($npc in @($support, $subject, $target)) {
            $npc.npc_module_squad_tactics = $enabled
            $npc.npc_squad_id = 4
            $npc.npc_module_cover_selection = $npc.entity_id -eq $subject.entity_id
            $npc.npc_module_dynamic_cover = $false
            $npc.npc_module_pursuit = $npc.entity_id -eq $subject.entity_id
            $npc.npc_module_engagement = $npc.entity_id -eq $subject.entity_id
            $npc.npc_module_search = $false
            $npc.npc_combat_wander_until_contact = $false
        }
        $prefix = if ($enabled) { 'group' } else { 'control' }
        $suffix = if ($side -eq 1) { 'right' } else { 'left' }
        $id = "${prefix}_${suffix}"
        $path = Join-Path $OutputDirectory "$id.json"
        Write-Json $path $scene
        @{id=$id; scene=$path; iridian=2; sirius=1; ticks=90; hz=60;
          layout='authored'; knowledge='contact'; profile='authored'}
    }
}
$scenarios = Join-Path $OutputDirectory 'scenarios.json'
Write-Json $scenarios $cases
$results = Join-Path $OutputDirectory 'runs'
& (Join-Path $project 'scripts/test_npc_battles.ps1') -Executable $Executable -ScenarioFile $scenarios `
    -OutputDirectory $results -Seed 73 -VerifyReplay
$choices = [ordered]@{}
foreach ($case in $cases) {
    $report = Get-Content -LiteralPath (Join-Path $results "$($case.id)-73.json") -Raw -Encoding UTF8 | ConvertFrom-Json
    $allies = @($report.actors | Where-Object faction -eq 'iridian' | Sort-Object entity)
    $reservations = @($report.events | Where-Object kind -eq 'cover_assigned')
    if ($allies.Count -ne 2 -or !$reservations -or $report.dropped_events -ne 0 -or
        @($reservations | Where-Object npc -ne $allies[1].entity).Count -ne 0) {
        throw "Missing assignment or another actor reserved a marker: $($case.id)"
    }
    if ($case.id -like 'group_*' -and $allies[1].squad.role -ne 'flanker') {
        throw "Expected the subject to be the flanker: $($case.id)"
    }
    $choices[$case.id] = [ordered]@{x=$reservations[0].position[0]; frame=$reservations[0].frame;
        route_m=$reservations[0].route_length; role=$allies[1].squad.role; marker=$reservations[0].marker}
}
if ([Math]::Abs($choices.control_left.x - $choices.control_right.x) -gt 0.1 -or
    [Math]::Abs($choices.group_left.x - $choices.control_left.x) -gt 0.1 -or
    [Math]::Abs($choices.group_right.x - $choices.control_right.x) -gt 0.1 -or
    @($choices.Values | Where-Object marker -ne $null).Count -ne 0) {
    throw "Unexpected side choice: $(ConvertTo-Json -InputObject $choices -Compress)"
}
Write-Json (Join-Path $OutputDirectory 'summary.json') $choices
Write-Output 'PASS: before confirmed covering fire the flanker kept the individual dynamic-cover choice; authored markers were not selected.'
