[CmdletBinding()]
param(
    [string]$Scene = (Join-Path (Split-Path -Parent $PSScriptRoot) 'levels/CombatTrainingGround.json'),
    [Parameter(Mandatory)][string]$Output,
    [switch]$PairWander
)
$ErrorActionPreference = 'Stop'
$sourcePath = (Resolve-Path -LiteralPath $Scene).Path
$outputPath = [IO.Path]::GetFullPath($Output)
if ($sourcePath -eq $outputPath) { throw 'Choose a separate output scene for the 2v2 arena.' }
$arena = Get-Content -LiteralPath $sourcePath -Raw -Encoding UTF8 | ConvertFrom-Json
$actors = @($arena.objects | Where-Object has_npc_combat | Sort-Object faction_id)
if ($actors.Count -ne 2 -or $actors[0].faction_id -ne 0 -or $actors[1].faction_id -ne 1) {
    throw 'The template needs one Iridian and one Sirius NPC.'
}
function Copy-Record($record) { ConvertTo-Json -InputObject $record -Depth 100 | ConvertFrom-Json }
$nextId = 1 + [int](($arena.objects | Measure-Object -Property entity_id -Maximum).Maximum)
foreach ($actor in $actors) {
    $guns = @($arena.objects | Where-Object entity_id -eq $actor.equipped_weapon)
    if ($guns.Count -ne 1 -or !$guns[0].has_weapon) { throw 'NPC has no equipped rifle in the template.' }
    # Only change the four demo actors. All walls, authored cover, and the editor
    # camera come from the normal training arena. No commands steer the match.
    foreach ($flag in @('perception','engagement','pursuit','stationary_fire','moving_fire',
        'search','automatic_tactics','cover_selection','peek_cycle','cover_reposition',
        'dynamic_cover','incoming_fire_reaction','squad_tactics','pair_wander','squad_radio')) {
        $actor | Add-Member -Force -NotePropertyName ("npc_module_" + $flag) -NotePropertyValue $true
    }
    $actor.invulnerable = $false
    $actor.npc_module_pair_wander = [bool]$PairWander
    $actor.position = @{x=-8.0; y=3.05; z=12.0}
    if ($actor.faction_id -eq 1) { $actor.position.z = -12.0 }
    $partner = Copy-Record $actor
    $rifle = Copy-Record $guns[0]
    $partner.id = $partner.entity_id = $nextId
    $rifle.id = $rifle.entity_id = $nextId + 1
    $nextId += 2
    $partner.object_name += ' (partner)'
    $partner.position.x = 8.0
    $rifle.object_name += ' (partner)'
    $rifle.weapon_owner = $partner.entity_id
    $partner.equipped_weapon = $partner.inventory_slots[0] = $rifle.entity_id
    $arena.objects += @($partner, $rifle)
}
$arena.scene_name = '2v2 squad arena'
$null = [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($outputPath))
[IO.File]::WriteAllText($outputPath, (ConvertTo-Json -InputObject $arena -Depth 100), [Text.UTF8Encoding]::new($false))
Write-Output $outputPath
