#Requires -Version 7.3
param(
    [Parameter(Mandatory)]
    [string] $BuildDirectory,
    [Parameter(Mandatory)]
    [string] $PackageDirectory,
    [ValidateRange(0, 3)] [int] $Grade = 3,
    [ValidateRange(0, 3)] [int] $DriveGrade = $Grade,
    [ValidateSet('sprint','crawler')] [string] $Tracked = 'sprint',
    [ValidateSet('4x4','6x6','8x8')] [string] $Wheeled = '4x4',
    [ValidateSet('asphalt','rubble','sand','mud','snow','ice')] [string] $Ground = 'asphalt',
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
# SurfaceProfile friction values for the static floor only. Keep hull finishes independent.
$floor = $scene.entities | Where-Object id -EQ '9d7417d0-9ce3-4793-83be-000000000005'
$groundBody = $floor.components | Where-Object type -EQ 'kinetik.rigid_body'
if ($groundBody.motion -ne 'static') { throw 'Missing static fleet floor' }
$groundBody.friction = @{asphalt=1; rubble=0.7; sand=0.55; mud=0.35; snow=0.25; ice=0.05}[$Ground]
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
    $src = Join-Path $root "assets/btr/hulls/basalt/basalt-m$Grade"
    $model = Get-Content -LiteralPath "$src.gltf" -Raw | ConvertFrom-Json -AsHashtable -Depth 64
    $top = @($model.nodes | Where-Object { $_.name -ceq 'Top' })
    if ($top.Count -ne 1 -or $top[0].translation.Count -ne 3 -or
        $model.buffers.Count -ne 1 -or $model.buffers[0].uri -cne "basalt-m$Grade.bin") {
        throw "Expected a BTR hull with a Top socket and one adjacent buffer ($stem)"
    }
    foreach ($image in $model.images) {
        if ($image.uri -cnotmatch '^basalt-m[0-3]-(base|normal|orm|emissive)\.png$') { throw 'Invalid hull texture' }
        Copy-Item -LiteralPath (Join-Path (Split-Path $src) $image.uri) -Destination $assets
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
        $source = Join-Path $root "assets/btr/chassis/$Chassis/$Chassis-m$DriveGrade-$side.gltf"
        $parts = & (Join-Path $PSScriptRoot 'split-chassis.ps1') -Source $source -OutputDirectory $assets
        foreach ($part in $parts) {
            $offset = @(foreach ($axis in 0..2) { $slot[0].translation[$axis] + $part.Offset[$axis] })
            $role = if ($part.Name -eq 'Frame') { 'fixed' }
            elseif ($part.Name -eq 'Link') { "$side-$Chassis" }
            elseif ($part.Name.StartsWith('Roller')) { "$side-roller" }
            elseif ($part.Index -eq 0) { "$side-front" }
            elseif ($part.Index -eq 1 -and $Chassis -eq '6x6') { "$side-middle" }
            elseif ($part.Index -eq 1 -and $Chassis -eq '8x8') { "$side-tandem" }
            else { "$side-rear" }
            Add-FleetPart $entity $transform $fit $originY $offset $part.File $role
        }
    }
    # Move each rotor into its own local frame. The housing and guards stay
    # in the original mesh. Share vertex storage with the parent and omit
    # the four atlas dependencies on the small, bare metal moving parts.
    $model.buffers[0].uri = "$stem.bin"
    $primitives = $model.meshes[0].primitives
    foreach ($side in 'C', 'L', 'R') {
        $rotor = @($primitives | Where-Object { $model.materials[$_.material].name.EndsWith(".Fan.$side") })
        if (!$rotor.Count) { continue }
        $pivot = $model.materials[$rotor[0].material].extras.pivot
        $name = "$stem-fan-$side"
        $fan = @{
            asset = $model.asset; buffers = $model.buffers; bufferViews = $model.bufferViews
            accessors = $model.accessors; scene = 0; scenes = @(@{nodes = @(0)})
            nodes = @(@{ mesh = 0; translation = @(foreach ($v in $pivot) { -$v }) })
            meshes = @(@{ primitives = $rotor })
            materials = @(foreach ($material in $model.materials) {
                @{pbrMetallicRoughness = @{
                    baseColorFactor = $material.pbrMetallicRoughness.baseColorFactor
                    roughnessFactor = 0.42; metallicFactor = 0.66
                }}
            })
        }
        $fan | ConvertTo-Json -Depth 64 -Compress | Set-Content -LiteralPath "$assets/$name.gltf" -Encoding utf8NoBOM
        Add-FleetPart $entity $transform $fit $originY $pivot "$name.gltf" "fan-$($side.ToLowerInvariant())"
    }
    $model.meshes[0].primitives = @($primitives | Where-Object { !$model.materials[$_.material].name.Contains('.Fan.') })
    # KMAP requires a referring instance for every resource. Stow alternate
    # meshes inside the opaque hull in static previews. The network scene
    # selects exactly one mesh and supplies its full transform.
    foreach ($level in 1..3) {
        $name = "basalt-m$Grade-lod$level"
        $folder = Join-Path (Split-Path $src) 'lod'
        $file = "$stem-lod$level.gltf"
        Copy-Item -LiteralPath "$folder/$name.gltf" -Destination "$assets/$file"
        Copy-Item -LiteralPath "$folder/$name.bin" -Destination $assets
        $role = @('hull-near', 'hull-mid', 'hull-far')[$level-1]
        Add-FleetPart $entity $transform 0.01 ($originY + 0.4*$fit) @(0,0,0) $file $role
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
    Copy-Item -LiteralPath "$src.bin" -Destination "$assets/$stem.bin"
    $model | ConvertTo-Json -Depth 64 -Compress | Set-Content -LiteralPath "$assets/$stem.gltf" -Encoding utf8NoBOM
    @{schemaVersion = 1; id = $mesh.asset} | ConvertTo-Json | Set-Content -LiteralPath "$assets/$stem.gltf.asset.meta" -Encoding utf8NoBOM
}

Set-FleetHull 0 $Tracked.ToLowerInvariant() 'pulse/pulse-m0'
Set-FleetHull 1 $Wheeled.ToLowerInvariant() 'shocker/shocker'
$source = Join-Path $stage 'fleet.scene.json'
$scene | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $source -Encoding utf8NoBOM
& $forge $source $assets $PackageDirectory | Out-Host
if ($LASTEXITCODE) { throw "Vehicle map compilation failed ($LASTEXITCODE)" }
$bindingsPath = Join-Path $PackageDirectory 'vehicle-parts.txt'
$bindings | Set-Content -LiteralPath $bindingsPath -Encoding utf8NoBOM
if ($PassThru) {
    [pscustomobject]@{ FleetSource = $stage; FleetBindings = $bindingsPath }
}
