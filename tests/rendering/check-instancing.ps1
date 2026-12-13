#Requires -Version 7.3
# Run on Windows with Vulkan validation enabled. Keep the source and package for inspection.
param([Parameter(Mandatory)][string] $BuildDirectory)

$ErrorActionPreference = 'Stop'
$root = Join-Path $PSScriptRoot '../..'
$stage = Join-Path $root "temp/phase10/Сетка экземпляров $([guid]::NewGuid().ToString('N'))"
$assets = Join-Path $stage 'assets'
$null = New-Item -ItemType Directory -Path $assets
foreach ($name in 'unit.gltf', 'unit.gltf.asset.meta') {
    Copy-Item -LiteralPath (Join-Path $root "tests/vehicle/assets/$name") -Destination $assets
}
$asset = (Get-Content -Raw -LiteralPath "$assets/unit.gltf.asset.meta" | ConvertFrom-Json).id

function Test-InstanceScene {
    param([string] $Case, [string] $Package, [array] $Entities, [int] $Draws, [int] $Triangles,
          [int] $ShadowDraws, [int] $ShadowTriangles, [int] $Allocations)
    $source = Join-Path $stage "$Case.scene.json"
    @{schemaVersion = 1; sceneId = '218d775f-a6fc-4b84-80d8-cd218fe74685'; entities = $entities} |
        ConvertTo-Json -Depth 10 -Compress | Set-Content -LiteralPath $source -Encoding utf8NoBOM
    & "$BuildDirectory/tools/forge/map/kinetik-forge-map.exe" $source $assets "$stage/$Case"
    if ($LASTEXITCODE) { throw "Forge failed with code $LASTEXITCODE" }

    $log = Join-Path $stage "$Case.log"
    $previousSync = $env:VK_LAYER_VALIDATE_SYNC
    try {
        $env:VK_LAYER_VALIDATE_SYNC = '1'
        & "$BuildDirectory/apps/sandbox/kinetik-sandbox-vulkan.exe" 120 --map "$stage/$Case/$Package" *> $log
        if ($LASTEXITCODE) { throw "Sandbox failed with code $LASTEXITCODE. See $log" }
    } finally {
        $env:VK_LAYER_VALIDATE_SYNC = $previousSync
    }
    $report = Get-Content -Raw -LiteralPath $log
    if ($report -cnotmatch "(?m)^scene_memory_bytes=[1-9][0-9]* scene_allocations=$Allocations scene_textures=0 scene_texture_bytes=0 scene_decoded_texture_bytes=0\s*$" -or
        $report -cnotmatch "(?m)^frames=120 rendered_meshes=1 rendered_instances=$($Entities.Count) draw_calls_per_frame=$Draws triangles_per_frame=$Triangles\s*$" -or
        $report -cnotmatch "(?m)^shadow_draws=$ShadowDraws shadow_triangles=$ShadowTriangles\s*$" -or
        $report -cnotmatch '(?m)^validation_errors=0\s*$') {
        throw "Unexpected memory, instance, draw or validation counts. See $log"
    }
    Get-Content -LiteralPath $log | Select-String '^(scene_memory_bytes=|frames=|shadow_draws|validation_errors=|gpu=|gpu_ms|cpu_record_submit_ms)'
}

# Interleaved finishes must batch across source order. The last 512-instance page has one instance.
$entities = foreach ($i in 0..1024) {
    $finish = @('clay', 'chalk', 'graphite')[$i % 3]
    @{
        id = 'bc9d6783-9552-4844-a2da-{0:d12}' -f ($i + 1)
        components = @(
            @{ type = 'kinetik.transform'; version = 1; parent = $null
               position = @(($i % 41 - 20), 0, ([math]::Floor($i / 41) - 12))
               rotation = @(0, 0, 0, 1); scale = @(0.8, 0.8, 0.8) }
            @{ type = 'kinetik.mesh'; version = 1; asset = $asset; finish = $finish }
        )
    }
}
Test-InstanceScene grid windows-client $entities 5 12300 3 12300 2

# 513 source instances span two pages. Each page batches MASK and OPAQUE while
# BLEND requires a separate draw per instance and casts no shadow. A final
# instance with a finish draws all three primitives as opaque in both passes.
$alphaAssets = Join-Path $stage 'alpha-assets'
Copy-Item -LiteralPath $assets -Destination $alphaAssets -Recurse
$assets = $alphaAssets
$gltf = Get-Content -Raw -LiteralPath "$assets/unit.gltf" | ConvertFrom-Json -AsHashtable
$gltf.materials = foreach ($mode in 'MASK', 'OPAQUE', 'BLEND') {
    @{alphaMode = $mode; alphaCutoff = 0.5; pbrMetallicRoughness = @{baseColorFactor = @(1, 0.1, 0.2, 0.5)}}
}
$attributes = $gltf.meshes[0].primitives[0].attributes
$gltf.meshes[0].primitives = foreach ($i in 0..2) { @{attributes = $attributes; material = $i} }
$gltf | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath "$assets/unit.gltf" -Encoding utf8NoBOM
$entities = foreach ($i in 0..513) {
    $mesh = @{ type = 'kinetik.mesh'; version = 1; asset = $asset }
    if ($i -eq 513) { $mesh.finish = 'chalk' }
    @{
        id = 'bc9d6783-9552-4844-a2da-{0:d12}' -f ($i + 1)
        components = @(
            @{ type = 'kinetik.transform'; version = 1; parent = $null
               position = @(($i % 25 - 12), 0, ([math]::Floor($i / 25) - 10))
               rotation = @(0, 0, 0, 1); scale = @(0.8, 0.8, 0.8) }
            $mesh
        )
    }
}
Test-InstanceScene alpha windows-client.kpak $entities 520 18504 7 12348 3
