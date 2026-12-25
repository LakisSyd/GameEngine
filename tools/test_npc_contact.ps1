param(
    [string]$Exe,
    [string]$Output,
    [ValidateRange(1, 600)][int]$TimeoutSeconds = 90
)

$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
if (!$Exe) { $Exe = Join-Path $project 'x64/Debug/DX_FrameWork.exe' }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
if (!$Output) {
    $Output = Join-Path ([IO.Path]::GetTempPath()) ("foyege-npc-contact-" + [guid]::NewGuid())
}
$null = New-Item -ItemType Directory -Path $Output -Force
$Output = (Resolve-Path -LiteralPath $Output).Path

# Use the authored floor, central wall, fighters and inventory references.
# The controlled cases move only the subject and disable opening patrols.
$scene = Get-Content -LiteralPath (Join-Path $project 'levels/CombatTrainingGround.json') -Raw |
    ConvertFrom-Json
$floor = $scene.objects | Where-Object object_name -eq 'Combat Arena Floor'
$wall = $scene.objects | Where-Object object_name -eq 'Central High Wall'
$observer = $scene.objects | Where-Object object_name -eq 'Iridian Arena NPC'
$subject = $scene.objects | Where-Object object_name -eq 'Sirius Arena NPC'
if (!$floor -or !$wall -or !$observer -or !$subject) {
    throw 'The authored combat arena is missing one of the fixture records.'
}
$weapons = @($scene.objects | Where-Object {
    $_.entity_id -in @($observer.equipped_weapon, $subject.equipped_weapon)
})
if ($weapons.Count -ne 2) { throw 'Expected two equipped weapons in the arena preset.' }
$scene.objects = @($floor, $wall, $observer, $subject) + $weapons
$observer.position = @{ x = 4.5; y = 3.05; z = -4.0 }
$observer.rotation = @{ x = 0; y = 3.2813011; z = 0 }
$subject.position = @{ x = 5.4; y = 3.05; z = 2.4 }
$subject.rotation = @{ x = 0; y = 0.1397089; z = 0 }
foreach ($actor in @($observer, $subject)) {
    $actor | Add-Member -NotePropertyName npc_combat_wander_until_contact -NotePropertyValue $false -Force
}
$scenePath = Join-Path $Output 'wall-scene.json'
$scene | ConvertTo-Json -Depth 100 -Compress | Set-Content -LiteralPath $scenePath -Encoding utf8

$setup = @(
    @{ tick = 1; faction = 'sirius'; actor = 0; action = 'hold' }
    @{ tick = 1; faction = 'sirius'; actor = 0; action = 'magazine'; rounds = 15 }
)

function Invoke-ContactCase([string]$Name, [object[]]$Actions) {
    $scriptPath = Join-Path $Output "$Name-script.json"
    $reportPath = Join-Path $Output "$Name-report.json"
    ConvertTo-Json -InputObject $Actions -Depth 8 -Compress |
        Set-Content -LiteralPath $scriptPath -Encoding utf8
    $processOptions = @{
        FilePath = $Exe
        WorkingDirectory = $project
        ArgumentList = @(
            '--npc-qa', '--ticks', '108', '--hz', '60', '--seed', '73'
            '--layout', 'authored', '--scene', ('"' + $scenePath + '"')
            '--script', ('"' + $scriptPath + '"'), '--report', ('"' + $reportPath + '"')
        )
        PassThru = $true
        WindowStyle = 'Hidden'
        RedirectStandardOutput = Join-Path $Output "$Name.stdout.txt"
        RedirectStandardError = Join-Path $Output "$Name.stderr.txt"
    }
    $process = Start-Process @processOptions
    if (!$process.WaitForExit($TimeoutSeconds * 1000)) {
        $process.Kill()
        throw "$Name timed out. Logs at $Output"
    }
    if ($process.ExitCode -ne 0) {
        throw "$Name failed ($($process.ExitCode)). $(Get-Content -LiteralPath $processOptions.RedirectStandardError -Raw)"
    }
    $report = Get-Content -LiteralPath $reportPath -Raw | ConvertFrom-Json
    if ($report.frames -ne 108 -or $report.script_actions.Count -ne $Actions.Count -or
        @($report.script_actions | Where-Object { !$_.accepted }).Count -ne 0) {
        throw "$Name did not execute the requested setup. Report at $reportPath"
    }
    $iridian = @($report.actors | Where-Object faction -eq 'iridian')
    if ($iridian.Count -ne 1) { throw "$Name unexpectedly changed the actor set." }
    return @($report.events | Where-Object npc -eq $iridian[0].entity)
}

$trace = @(Invoke-ContactCase 'brief-occlusion' ($setup + @(
    @{ tick = 6; faction = 'sirius'; actor = 0; action = 'reload' }
    @{ tick = 18; faction = 'sirius'; actor = 0; action = 'move'; position = @(0.0, 3.05, 2.4) }
    @{ tick = 48; faction = 'sirius'; actor = 0; action = 'move'; position = @(5.4, 3.05, 2.4) }
)))
$seenReload = @($trace | Where-Object { $_.kind -eq 'reload_observed' -and $_.frame -lt 18 })
$lost = @($trace | Where-Object { $_.kind -eq 'contact_changed' -and !$_.visible })
$back = @($trace | Where-Object { $_.kind -eq 'contact_changed' -and $_.visible -and $_.frame -ge 18 })
$wrongSearch = @($trace | Where-Object {
    $_.kind -eq 'state_changed' -and $_.to -eq 'Searching' -and $_.frame -lt 48
})
if ($seenReload.Count -eq 0 -or $lost.Count -ne 1 -or !$lost[0].rechecking -or
    $lost[0].frame -ne 18 -or $lost[0].last_known_position[0] -lt 4.5 -or
    $back.Count -eq 0 -or $back[0].frame -ne 48 -or $wrongSearch.Count -ne 0) {
    throw "Brief occlusion did not preserve the visible point and reacquire on schedule. Logs at $Output"
}
[Console]::WriteLine('PASS: visible reload, 30-tick contact recheck and reacquisition without search')

$trace = @(Invoke-ContactCase 'hidden-reload' ($setup + @(
    @{ tick = 1; faction = 'sirius'; actor = 0; action = 'move'; position = @(0.0, 3.05, 2.4) }
    @{ tick = 6; faction = 'sirius'; actor = 0; action = 'reload' }
    @{ tick = 66; faction = 'sirius'; actor = 0; action = 'move'; position = @(5.4, 3.05, 2.4) }
)))
$reload = @($trace | Where-Object kind -eq 'reload_observed')
$visible = @($trace | Where-Object { $_.kind -eq 'contact_changed' -and $_.visible })
if ($reload.Count -ne 1 -or $visible.Count -ne 1 -or
    $reload[0].frame -lt 66 -or $visible[0].frame -ne 66) {
    throw "Reload or visibility was observed before reveal, or not observed after reveal. Logs at $Output"
}
[Console]::WriteLine("PASS: reload behind the wall remained unobserved until real reveal. Reports at $Output")
