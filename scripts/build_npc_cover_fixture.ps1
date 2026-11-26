param(
    [Parameter(Mandatory=$true)][string]$Scene,
    [Parameter(Mandatory=$true)][string]$Output
)
$ErrorActionPreference = 'Stop'
$arena = Get-Content -LiteralPath $Scene -Raw | ConvertFrom-Json

function Clone-Value($value) {
    $value | ConvertTo-Json -Depth 100 | ConvertFrom-Json
}
function Set-Position($actor, [float]$x, [float]$z, [float]$yaw) {
    $actor.position.x = $x
    $actor.position.y = 3.0
    $actor.position.z = $z
    $actor.rotation.x = 0.0
    $actor.rotation.y = $yaw
    $actor.rotation.z = 0.0
}
function Get-One([scriptblock]$condition, [string]$name) {
    $matches = @($arena.objects | Where-Object $condition)
    if ($matches.Count -ne 1) { throw "Expected exactly one $name, found $($matches.Count)" }
    Clone-Value $matches[0]
}
$floor = Get-One { $_.object_name -eq 'Combat Arena Floor' } 'arena floor'
$wall = Get-One { $_.object_name -eq 'Central High Wall' } 'central wall'
$cover = Get-One { $_.has_npc_cover_point -and $_.entity_id -eq 100 } 'central cover marker 100'
$duplicate = Clone-Value $cover
$duplicate.id = $duplicate.entity_id = 202
$duplicate.object_name = 'NPC Cover Point 202 (overlapping fixture)'
$duplicate.position.x = -2.45
$duplicate.npc_cover_peek_offset[0] = -1.4
$first = Get-One { $_.has_npc_combat -and $_.faction_id -eq 0 } 'Iridian NPC'
$second = Clone-Value $first
$target = Get-One { $_.has_npc_combat -and $_.faction_id -eq 1 } 'Sirius NPC'
$firstWeapon = Get-One { $_.has_weapon -and $_.entity_id -eq $first.equipped_weapon } 'Iridian rifle'
$secondWeapon = Clone-Value $firstWeapon
$targetWeapon = Get-One { $_.has_weapon -and $_.entity_id -eq $target.equipped_weapon } 'Sirius rifle'
$second.id = $second.entity_id = 200
$second.object_name = 'Iridian Arena NPC (cover fixture ally)'
$secondWeapon.id = $secondWeapon.entity_id = 201
$secondWeapon.weapon_owner = 200
$second.inventory_slots[0] = 201
$second.equipped_weapon = 201

# Both defenders can see the target around the left edge of the only wall.
# Their two authored markers have separate IDs and the same peek point.
Set-Position $first -5.6 -1.75 ([Math]::PI)
Set-Position $second -5.6 -3.15 ([Math]::PI)
Set-Position $target -4.25 4.0 0.0
foreach ($actor in @($first, $second, $target)) {
    $actor.npc_combat_wander_until_contact = $false
    $actor.npc_module_stationary_fire = $false
    $actor.npc_module_moving_fire = $false
    $actor.npc_module_automatic_tactics = $true
    $actor.npc_module_dynamic_cover = $false
    $actor.npc_module_peek_cycle = $false
    $actor.npc_module_perception = $true
    $actor.npc_module_engagement = $true
}
foreach ($actor in @($first, $second)) {
    $actor.npc_module_cover_selection = $true
    $actor.npc_tactical_selected_style = 3
}
$target.npc_module_cover_selection = $false
$arena.scene_name = 'QA - Allied cover reservation collision'
$arena.objects = @($floor,$first,$firstWeapon,$second,$secondWeapon,$target,$targetWeapon,$wall,$cover,$duplicate)
$contents = $arena | ConvertTo-Json -Depth 100
$path = [IO.Path]::GetFullPath($Output)
$null = [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path))
[IO.File]::WriteAllText($path, $contents, [Text.UTF8Encoding]::new($false))
