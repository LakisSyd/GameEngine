[CmdletBinding()]
param(
    [string]$Executable,
    [string]$OutputDirectory,
    [string]$CompareTo,
    [string]$ScenarioFile,
    [ValidateSet('full', 'minimal', 'squad', 'authored')]
    [string]$Profile,
    [string[]]$Case,
    [uint32[]]$Seed = @(11, 29, 47),
    [switch]$Stress,
    [ValidateRange(1, 120000)]
    [int]$StressTicks = 360,
    [switch]$VerifyReplay,
    [ValidateRange(1, 3600)]
    [int]$TimeoutSeconds = 180
)

$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
if (!$Executable) {
    $Executable = @(
        (Join-Path (Split-Path -Parent $project) 'x64/Debug/DX_FrameWork.exe'),
        (Join-Path $project 'x64/Debug/DX_FrameWork.exe')
    ) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } |
        ForEach-Object { Get-Item -LiteralPath $_ } | Sort-Object LastWriteTimeUtc -Descending |
        Select-Object -First 1 -ExpandProperty FullName
    if (!$Executable) { throw 'Build Debug x64 first or pass -Executable.' }
}
if (!$OutputDirectory) {
    $OutputDirectory = Join-Path $project ('tools\qa_npc\' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
}
$Executable = (Resolve-Path -LiteralPath $Executable).Path
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)

# Each case launches a fresh engine process, so Bullet, NavMesh and weapon
# state from a previous battle cannot leak into the following seed.
$scenarios = @(
    [pscustomobject]@{ id='duel';       scene='levels/CombatTrainingGround.json'; iridian=1; sirius=1; ticks=900;  hz=60; layout='open';     knowledge='unaware'; profile='full' }
    [pscustomobject]@{ id='outnumbered';scene='levels/CombatTrainingGround.json'; iridian=1; sirius=3; ticks=900;  hz=60; layout='open';     knowledge='unaware'; profile='full' }
    [pscustomobject]@{ id='equal';      scene='levels/CombatTrainingGround.json'; iridian=4; sirius=4; ticks=1200; hz=60; layout='occluded'; knowledge='contact'; profile='full' }
    [pscustomobject]@{ id='authored';   scene='levels/CombatTrainingGround.json'; iridian=1; sirius=1; ticks=1200; hz=60; layout='authored'; knowledge='unaware'; profile='full' }
)
if ($ScenarioFile) {
    # Windows PowerShell may emit a JSON array as one pipeline object.
    # Enumerate it so distinct cases remain distinct scenarios below.
    $scenarios = @(Get-Content -LiteralPath $ScenarioFile -Raw |
        ConvertFrom-Json | ForEach-Object { $_ })
}
if ($Stress) {
    $scenarios += [pscustomobject]@{ id='stress'; scene='levels/CombatTrainingGround.json'; iridian=50; sirius=50; ticks=$StressTicks; hz=60; layout='open'; knowledge='unaware'; profile='full' }
}
if ($Profile) {
    foreach ($scenario in $scenarios) { $scenario.profile = $Profile }
}
if ($Case) {
    $available = @($scenarios | ForEach-Object { $_.id })
    foreach ($id in $Case) {
        if ($id -notin $available) { throw "Unknown case: $id" }
    }
    $scenarios = @($scenarios | Where-Object { $_.id -in $Case })
}
if (!$scenarios.Count -or !$Seed.Count) { throw 'Select at least one scenario and seed.' }
if (@($Seed | Sort-Object -Unique).Count -ne $Seed.Count) { throw 'Use distinct seeds.' }
if (@($scenarios.id | Sort-Object -Unique).Count -ne $scenarios.Count) {
    throw 'Scenario IDs must be unique.'
}

$null = New-Item -ItemType Directory -Force -Path $OutputDirectory
$matrixPath = Join-Path $OutputDirectory 'matrix.json'
if (Test-Path -LiteralPath $matrixPath) {
    throw "Output directory already contains a matrix. Use a fresh directory: $OutputDirectory"
}
function Read-Json([string]$path) {
    Get-Content -LiteralPath $path -Raw -Encoding UTF8 | ConvertFrom-Json
}

function Write-Json([string]$path, $value) {
    $json = ConvertTo-Json -InputObject $value -Depth 32
    [IO.File]::WriteAllText($path, $json, [Text.UTF8Encoding]::new($false))
}

function Invoke-NpcBattle($scenario, [uint32]$seedValue, [string]$resultPath) {
    # Windows does not allow double quotes inside paths. Pass scene/report as
    # explicitly quoted arguments because Start-Process joins ArgumentList.
    $argsForBattle = @('--npc-qa', '--scene', ('"{0}"' -f $scenario.scene),
        '--seed', "$seedValue", '--iridian', "$($scenario.iridian)",
        '--sirius', "$($scenario.sirius)", '--ticks', "$($scenario.ticks)",
        '--hz', "$($scenario.hz)", '--layout', $scenario.layout,
        '--knowledge', $scenario.knowledge, '--profile', $scenario.profile,
        '--report', ('"{0}"' -f $resultPath))
    if ($scenario.player_target) { $argsForBattle += '--player-target' }
    if ($scenario.script) { $argsForBattle += @('--script', ('"{0}"' -f $scenario.script)) }
    if (Test-Path -LiteralPath $resultPath) {
        throw "A report already exists: $resultPath"
    }
    $stderrPath = "$resultPath.stderr.log"
    $battle = Start-Process -FilePath $Executable -WorkingDirectory $project `
        -ArgumentList $argsForBattle -WindowStyle Hidden -RedirectStandardError $stderrPath -PassThru
    try {
        if (!$battle.WaitForExit($TimeoutSeconds * 1000)) {
            Stop-Process -Id $battle.Id -Force -ErrorAction SilentlyContinue
            throw "Battle timed out after $TimeoutSeconds seconds: $($scenario.id), seed $seedValue"
        }
        # Start-Process on Windows PowerShell can leave ExitCode unset after
        # WaitForExit even when the process produced its complete report.
        if (($null -ne $battle.ExitCode -and $battle.ExitCode -ne 0) -or
            !(Test-Path -LiteralPath $resultPath)) {
            $detail = (Get-Content -LiteralPath $stderrPath -Tail 8) -join ' '
            throw "Battle failed or report missing (exit $($battle.ExitCode)): $($scenario.id), seed $seedValue. $detail"
        }
        Read-Json $resultPath
    } finally {
        $battle.Dispose()
    }
}

$prior = @{}
if ($CompareTo) {
    $baseline = Read-Json (Join-Path (Resolve-Path -LiteralPath $CompareTo).Path 'matrix.json')
    foreach ($row in $baseline.runs) { $prior["$($row.case):$($row.seed)"] = $row }
}
$runs = [Collections.Generic.List[object]]::new()
$comparisons = [Collections.Generic.List[object]]::new()
function Select-DeterministicFields($report) {
    $queries = [ordered]@{}
    foreach ($entry in $report.performance.PSObject.Properties) {
        if ($entry.Name -notlike '*_ms') { $queries[$entry.Name] = $entry.Value }
    }
    ConvertTo-Json -InputObject @($report.frames, $report.metrics, $report.actors,
        $report.player_target, $queries, $report.events, $report.script_actions) -Depth 32 -Compress
}

foreach ($scenario in $scenarios) {
    if ($scenario.id -notmatch '^[A-Za-z0-9_-]+$') { throw "Invalid scenario id: $($scenario.id)" }
    if ($scenario.layout -notin @('open','occluded','authored') -or
        $scenario.knowledge -notin @('unaware','contact') -or
        $scenario.profile -notin @('full','minimal','squad','authored')) {
        throw "Invalid scenario options: $($scenario.id)"
    }
    if ($scenario.iridian -notin 1..50 -or
        ($scenario.player_target -and ($scenario.sirius -lt 0 -or $scenario.sirius -gt 50)) -or
        (!$scenario.player_target -and $scenario.sirius -notin 1..50) -or
        ($scenario.player_target -and $scenario.layout -ne 'authored') -or
        $scenario.hz -lt 15 -or $scenario.hz -gt 120 -or
        $scenario.ticks -lt 1 -or $scenario.ticks -gt 120000) {
        throw "Invalid roster, duration, or tick rate: $($scenario.id)"
    }
    $scenePath = if ([IO.Path]::IsPathRooted($scenario.scene)) { $scenario.scene }
        else { Join-Path $project $scenario.scene }
    $sceneHash = (Get-FileHash -LiteralPath $scenePath -Algorithm SHA256).Hash
    $scriptHash = if ($scenario.script) {
        $scriptPath = if ([IO.Path]::IsPathRooted($scenario.script)) { $scenario.script }
            else { Join-Path $project $scenario.script }
        (Get-FileHash -LiteralPath $scriptPath -Algorithm SHA256).Hash
    }
    foreach ($seedValue in $Seed) {
        $key = "$($scenario.id):$seedValue"
        $file = "$($scenario.id)-$seedValue.json"
        Write-Host "Running $key ($($scenario.iridian)v$($scenario.sirius), $($scenario.ticks) ticks)"
        $report = Invoke-NpcBattle $scenario $seedValue (Join-Path $OutputDirectory $file)
        if ($report.version -ne 1 -or !$report.metrics -or $report.frames -ne $scenario.ticks -or
            $report.metrics.actors -lt 2 -or
            ($scenario.layout -ne 'authored' -and
                $report.metrics.actors -ne ($scenario.iridian + $scenario.sirius))) {
            throw "Report schema, tick count, or roster mismatch: $file"
        }
        if ($report.metrics.sprint_shots -ne 0 -or $report.metrics.shots_without_confirmed_contact -ne 0) {
            throw "A shot violated a locomotion or perception contract: $file"
        }
        $runs.Add([ordered]@{ case=$scenario.id; seed=$seedValue; scene_sha256=$sceneHash; script_sha256=$scriptHash
            parameters=$scenario; report=$file; metrics=$report.metrics
            factions=$report.factions; performance=$report.performance
            timing=$report.timing; runtime=$report.runtime })
        if ($VerifyReplay) {
            $repeatFile = "$($scenario.id)-$seedValue-repeat.json"
            $repeat = Invoke-NpcBattle $scenario $seedValue (Join-Path $OutputDirectory $repeatFile)
            if ((Select-DeterministicFields $report) -cne (Select-DeterministicFields $repeat)) {
                throw "Repeat diverged for $key. Compare $file with $repeatFile."
            }
        }
        if ($CompareTo) {
            $old = $prior[$key]
            if (!$old) { throw "Baseline is missing $key" }
            if ($old.scene_sha256 -ne $sceneHash -or $old.script_sha256 -ne $scriptHash -or
                (ConvertTo-Json -InputObject $old.parameters -Compress) -ne
                (ConvertTo-Json -InputObject $scenario -Compress)) {
                throw "Baseline scenario differs for $key"
            }
            $delta = [ordered]@{}
            foreach ($metric in $report.metrics.PSObject.Properties) {
                $previous = $old.metrics.PSObject.Properties[$metric.Name]
                if ($previous -and $previous.Value -is [ValueType] -and $metric.Value -is [ValueType]) {
                    $delta[$metric.Name] = [double]$metric.Value - [double]$previous.Value
                }
            }
            $comparisons.Add([ordered]@{ case=$scenario.id; seed=$seedValue; delta=$delta })
        }
    }
}
Write-Json $matrixPath ([ordered]@{
    schema_version=1
    executable_sha256=(Get-FileHash -LiteralPath $Executable -Algorithm SHA256).Hash
    repeat_verified=[bool]$VerifyReplay
    runs=$runs.ToArray()
    comparisons=$comparisons.ToArray()
})
Write-Host "NPC battle matrix: $matrixPath"
