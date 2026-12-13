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
$source = Join-Path $stage 'grid.scene.json'
@{schemaVersion = 1; sceneId = '218d775f-a6fc-4b84-80d8-cd218fe74685'; entities = $entities} |
    ConvertTo-Json -Depth 10 -Compress | Set-Content -LiteralPath $source -Encoding utf8NoBOM
& "$BuildDirectory/tools/forge/map/kinetik-forge-map.exe" $source $assets "$stage/package"
if ($LASTEXITCODE) { throw "Forge failed with code $LASTEXITCODE" }

$log = Join-Path $stage 'sandbox.log'
$previousSync = $env:VK_LAYER_VALIDATE_SYNC
try {
    $env:VK_LAYER_VALIDATE_SYNC = '1'
    & "$BuildDirectory/apps/sandbox/kinetik-sandbox-vulkan.exe" 120 --map "$stage/package/windows-client" *> $log
    if ($LASTEXITCODE) { throw "Sandbox failed with code $LASTEXITCODE. See $log" }
} finally {
    $env:VK_LAYER_VALIDATE_SYNC = $previousSync
}
$report = Get-Content -Raw -LiteralPath $log
if ($report -cnotmatch '(?m)^frames=120 rendered_meshes=1 rendered_instances=1025 draw_calls_per_frame=5 triangles_per_frame=12300\s*$' -or
    $report -cnotmatch '(?m)^shadow_draws=3 shadow_triangles=12300\s*$' -or
    $report -cnotmatch '(?m)^validation_errors=0\s*$') {
    throw "Unexpected instance, draw or validation counts. See $log"
}
Get-Content -LiteralPath $log | Select-String '^(frames=|validation_errors=|gpu=|gpu_ms|cpu_record_submit_ms)'
