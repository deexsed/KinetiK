#Requires -Version 7.3
param(
    [Parameter(Mandatory)]
    [string] $BuildDirectory,
    [Parameter(Mandatory)]
    [string] $PackageDirectory
)

$ErrorActionPreference = 'Stop'
$root = Join-Path $PSScriptRoot '../..'
$forge = Join-Path $BuildDirectory 'tools/forge/map/kinetik-forge-map.exe'
$stage = Join-Path $root "temp/phase9/btr-source-$([guid]::NewGuid().ToString('N'))"
$assets = Join-Path $stage 'assets'
$null = New-Item -ItemType Directory -Path $assets
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'assets/unit.gltf'), (Join-Path $PSScriptRoot 'assets/unit.gltf.asset.meta') -Destination $assets
$scene = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'fleet.scene.json') | ConvertFrom-Json

function Set-FleetHull([int] $Index, [string] $Name) {
    $stem = "$Name-m0"
    $src = Join-Path $root "assets/btr/hulls/$Name/$stem"
    $model = Get-Content -LiteralPath "$src.gltf" -Raw | ConvertFrom-Json -AsHashtable -Depth 64
    $top = @($model.nodes | Where-Object { $_.name -ceq 'Top' })
    if ($top.Count -ne 1 -or $top[0].translation.Count -ne 3 -or
        $model.buffers.Count -ne 1 -or $model.buffers[0].uri -cne "$stem.bin") {
        throw "Expected a BTR hull with a Top socket and one adjacent buffer ($stem)"
    }
    $entity = $scene.entities[$Index]
    $transform = $entity.components | Where-Object type -eq 'kinetik.transform'
    $mesh = $entity.components | Where-Object type -eq 'kinetik.mesh'
    # Apply a uniform fit to the 3.35 m M0 hull. Cancel the scene's box scale
    # so the collision contract and the visual proportions stay independent.
    $fit = $transform.scale[2] / 3.35
    $mount = $top[0].translation
    $active = $model.scenes[$model.scene]
    $wrapper = @{
        children = $active.nodes
        translation = @(0, ((0.32 - $mount[1] * $fit) / $transform.scale[1]), 0)
        scale = @(foreach ($size in $transform.scale) { $fit / $size })
    }
    $active.nodes = @($model.nodes.Count)
    $model.nodes += $wrapper
    # This is a derived mesh. Keep its identity separate from the original asset.
    $mesh.asset = '714fcb1a-74bb-4afe-bfa0-{0:d12}' -f ($Index + 1)
    $mesh.PSObject.Properties.Remove('finish')
    Copy-Item -LiteralPath "$src.bin" -Destination $assets
    $model | ConvertTo-Json -Depth 64 -Compress | Set-Content -LiteralPath "$assets/$stem.gltf" -Encoding utf8NoBOM
    @{schemaVersion = 1; id = $mesh.asset} | ConvertTo-Json | Set-Content -LiteralPath "$assets/$stem.gltf.asset.meta" -Encoding utf8NoBOM
}

Set-FleetHull 0 'medium'
Set-FleetHull 1 'light'
$source = Join-Path $stage 'fleet.scene.json'
$scene | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $source -Encoding utf8NoBOM
& $forge $source $assets $PackageDirectory
if ($LASTEXITCODE) { throw "Vehicle map compilation failed ($LASTEXITCODE)" }
