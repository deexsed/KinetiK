#Requires -Version 7.3
param(
    [Parameter(Mandatory)]
    [string] $BuildDirectory,
    [Parameter(Mandatory)]
    [string] $PackageDirectory,
    [switch] $PassThru,
    [switch] $Duel
)

$ErrorActionPreference = 'Stop'
$root = Join-Path $PSScriptRoot '../..'
$forge = Join-Path $BuildDirectory 'tools/forge/map/kinetik-forge-map.exe'
$stage = Join-Path $root "temp/phase9/btr-source-$([guid]::NewGuid().ToString('N'))"
$assets = Join-Path $stage 'assets'
$null = New-Item -ItemType Directory -Path $assets
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'assets/unit.gltf'), (Join-Path $PSScriptRoot 'assets/unit.gltf.asset.meta') -Destination $assets
$scene = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'fleet.scene.json') | ConvertFrom-Json
if ($Duel) {
    $opponent = $scene.entities[1].components[0]
    $opponent.position = @(-2.5, 0.88, -7)
    $opponent.rotation = @(0, 1, 0, 0)
}

$bindings = [Collections.Generic.List[string]]::new()

function Add-FleetPart($Body, $Transform, $Fit, $OriginY, $Offset, $File, $Role) {
    $number = $bindings.Count + 1
    $id = 'ba97bdbc-aaf4-4a85-8752-{0:d12}' -f $number
    $asset = '393aab12-4118-4f2f-9c4f-{0:d12}' -f $number
    @{schemaVersion = 1; id = $asset} | ConvertTo-Json | Set-Content -LiteralPath "$assets/$File.asset.meta" -Encoding utf8NoBOM
    $rotation = [Numerics.Quaternion]::new.Invoke($Transform.rotation)
    $local = [Numerics.Vector3]::new.Invoke($Offset)
    $delta = [Numerics.Vector3]::Transform($local, $rotation) * [float] $Fit
    $position = @($Transform.position[0] + $delta.X
                  $Transform.position[1] + $delta.Y
                  $Transform.position[2] + $delta.Z)
    $position[1] += $OriginY
    $scene.entities += @{
        id = $id
        components = @(
            @{type = 'kinetik.transform'; version = 1; parent = $null; position = $position
              rotation = $Transform.rotation; scale = @($Fit, $Fit, $Fit)}
            @{type = 'kinetik.mesh'; version = 1; asset = $asset}
        )
    }
    $bindings.Add("${id}:$($Body.id):$Role")
}

function Set-FleetHull([int] $Index, [string] $Chassis, [string] $Module) {
    $stem = "hull-$Index"
    $src = Join-Path $root 'assets/btr/hulls/medium/medium-m3'
    $model = Get-Content -LiteralPath "$src.gltf" -Raw | ConvertFrom-Json -AsHashtable -Depth 64
    $top = @($model.nodes | Where-Object { $_.name -ceq 'Top' })
    if ($top.Count -ne 1 -or $top[0].translation.Count -ne 3 -or
        $model.buffers.Count -ne 1 -or $model.buffers[0].uri -cne 'medium-m3.bin') {
        throw "Expected a BTR hull with a Top socket and one adjacent buffer ($stem)"
    }
    $entity = $scene.entities[$Index]
    $transform = $entity.components | Where-Object type -eq 'kinetik.transform'
    $mesh = $entity.components | Where-Object type -eq 'kinetik.mesh'
    # Apply a uniform fit to the 3.35 m hull. Cancel the scene's box scale
    # so the collision contract and the visual proportions stay independent.
    $fit = $transform.scale[2] / 3.35
    $mount = $top[0].translation
    $originY = 0.34 * $fit - $transform.position[1]
    $topSrc = Join-Path $root "assets/btr/weapons/$Module"
    $topStem = Split-Path -Leaf $topSrc
    # Use the standard emissiveFactor fallback for optional HDR emission in the LDR renderer.
    $visual = Get-Content -LiteralPath "$topSrc.gltf" -Raw | ConvertFrom-Json -AsHashtable -Depth 64
    if ($visual.extensionsRequired.Count -or $visual.extensionsUsed.Count -ne 1 -or
        $visual.extensionsUsed[0] -cne 'KHR_materials_emissive_strength' -or
        $visual.buffers.Count -ne 1 -or $visual.buffers[0].uri -cne "$topStem.bin") {
        throw "Unexpected BTR material or buffer layout ($topStem)"
    }
    $visual.Remove('extensionsUsed')
    foreach ($material in $visual.materials) {
        if ($material.extensions) {
            $material.extensions.Remove('KHR_materials_emissive_strength')
            if (!$material.extensions.Count) { $material.Remove('extensions') }
        }
    }
    $visual | ConvertTo-Json -Depth 64 -Compress | Set-Content -LiteralPath "$assets/$topStem.gltf" -Encoding utf8NoBOM
    Copy-Item -LiteralPath "$topSrc.bin" -Destination $assets
    Add-FleetPart $entity $transform $fit $originY $mount "$topStem.gltf" 'top'
    foreach ($side in 'left', 'right') {
        $socket = 'Chassis.' + $side.Substring(0, 1).ToUpperInvariant()
        $slot = @($model.nodes | Where-Object { $_.name -ceq $socket })
        if ($slot.Count -ne 1 -or $slot[0].translation.Count -ne 3) { throw "Missing socket $socket" }
        $source = Join-Path $root "assets/btr/chassis/$Chassis/$Chassis-m0-$side.gltf"
        $parts = & (Join-Path $PSScriptRoot 'split-chassis.ps1') -Source $source -OutputDirectory $assets
        foreach ($part in $parts) {
            $offset = @(foreach ($axis in 0..2) { $slot[0].translation[$axis] + $part.Offset[$axis] })
            $role = if ($Chassis -eq 'sprint') {
                if ($part.Wheel) { "$side-roller" } else { $side }
            } elseif (!$part.Wheel) { 'fixed' }
            elseif ($part.Index -eq 0) { "$side-front" } else { "$side-rear" }
            Add-FleetPart $entity $transform $fit $originY $offset $part.File $role
        }
    }
    $active = $model.scenes[$model.scene]
    $wrapper = @{
        children = $active.nodes
        translation = @(0, ($originY / $transform.scale[1]), 0)
        scale = @(foreach ($size in $transform.scale) { $fit / $size })
    }
    $active.nodes = @($model.nodes.Count)
    $model.nodes += $wrapper
    # This is a derived mesh. Keep its identity separate from the original asset.
    $mesh.asset = '714fcb1a-74bb-4afe-bfa0-{0:d12}' -f ($Index + 1)
    $mesh.PSObject.Properties.Remove('finish')
    $model.buffers[0].uri = "$stem.bin"
    Copy-Item -LiteralPath "$src.bin" -Destination "$assets/$stem.bin"
    $model | ConvertTo-Json -Depth 64 -Compress | Set-Content -LiteralPath "$assets/$stem.gltf" -Encoding utf8NoBOM
    @{schemaVersion = 1; id = $mesh.asset} | ConvertTo-Json | Set-Content -LiteralPath "$assets/$stem.gltf.asset.meta" -Encoding utf8NoBOM
}

Set-FleetHull 0 'sprint' 'pulse/pulse-m0'
Set-FleetHull 1 '4x4' 'shocker/shocker'
$source = Join-Path $stage 'fleet.scene.json'
$scene | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $source -Encoding utf8NoBOM
& $forge $source $assets $PackageDirectory | Out-Host
if ($LASTEXITCODE) { throw "Vehicle map compilation failed ($LASTEXITCODE)" }
$bindingsPath = Join-Path $PackageDirectory 'vehicle-parts.txt'
$bindings | Set-Content -LiteralPath $bindingsPath -Encoding utf8NoBOM
if ($PassThru) {
    [pscustomobject]@{ FleetSource = $stage; FleetBindings = $bindingsPath }
}
