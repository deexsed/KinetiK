#Requires -Version 7.3
# Run from Windows with the Studio Qt kit and the Vulkan SDK on PATH.
param([Parameter(Mandatory)] [string] $BuildDirectory)

$ErrorActionPreference = 'Stop'
$root = Join-Path $PSScriptRoot '../..'
$assets = Join-Path $root 'assets/btr/map/steel-carnival-1889/assets'
$temp = Join-Path $root 'temp/phase10'
$author = & "$BuildDirectory/apps/studio/kinetik-garden-check.exe" $assets $temp --keep
if ($LASTEXITCODE -or ($author -join "`n") -cnotmatch '(?m)^garden_directory=(garden-[A-Za-z0-9]+)$') {
    throw 'Studio failed to create and reopen the garden'
}
$stage = Join-Path $temp $Matches[1]
$scene = Join-Path $stage 'Часовой сад.scene.json'
$source = Get-Content -LiteralPath $scene -Raw | ConvertFrom-Json
$package = Join-Path $stage 'package'
Write-Host "Garden scene: $scene"
& "$BuildDirectory/tools/forge/map/kinetik-forge-map.exe" $scene $assets $package *> "$stage/forge.log"
if ($LASTEXITCODE -or (Get-Content -LiteralPath "$stage/forge.log" -Raw) -cnotmatch '(?m)^revision=([0-9a-f]{64})\s*$') {
    throw "Forge failed. See $stage/forge.log"
}
$identity = "map=$($source.sceneId) revision=$($Matches[1])"
$entities = $source.entities.id | Sort-Object

function Read-GardenReport([string] $Log) {
    if ($LASTEXITCODE) { throw "Process failed with code $LASTEXITCODE. See $Log" }
    $lines = Get-Content -LiteralPath $Log
    $ids = $lines | Where-Object { $_.StartsWith('entity=') } | ForEach-Object { $_.Substring(7) } | Sort-Object
    if ($entities.Count -ne 34 -or ($ids -join ',') -cne ($entities -join ',')) {
        throw "The runtime entity list differs from the source scene. See $Log"
    }
    return ($lines -join "`n")
}

& "$BuildDirectory/apps/server/kinetik-game-server.exe" --map "$package/linux-server.kpak" *> "$stage/server.log"
$server = Read-GardenReport "$stage/server.log"
if (!$server.Contains("$identity objects=34 static_boxes=14") -or
    !$server.Contains('collision_boxes=14 dynamic_boxes=0 kinematic_boxes=0 destructible_segments=4 ')) {
    throw "Unexpected server map or collision data. See $stage/server.log"
}

$previousSync = $env:VK_LAYER_VALIDATE_SYNC
try {
    $env:VK_LAYER_VALIDATE_SYNC = '1'
    foreach ($quality in 'low', 'ultra') {
        $log = Join-Path $stage "$quality.log"
        & "$BuildDirectory/apps/sandbox/kinetik-sandbox-vulkan.exe" 180 --map "$package/windows-client.kpak" --quality $quality *> $log
        $client = Read-GardenReport $log
        if (($client -split "`n") -cnotcontains $identity -or
            $client -cnotmatch '(?m)^frames=180 rendered_meshes=10 rendered_instances=34 draw_calls_per_frame=[1-9]\d* triangles_per_frame=[1-9]\d*$' -or
            $client -cnotmatch '(?m)^shadow_draws=[1-9]\d* shadow_triangles=[1-9]\d*$' -or
            $client -cnotmatch '(?m)^validation_errors=0$') {
            throw "Unexpected client scene, geometry, shadows or validation result. See $log"
        }
        Get-Content -LiteralPath $log | Select-String '^(frames=|shadow_draws=|validation_errors=)'
    }
} finally {
    $env:VK_LAYER_VALIDATE_SYNC = $previousSync
}
Write-Host "Garden verified: $identity"
