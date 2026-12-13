#Requires -Version 7.3
[CmdletBinding(DefaultParameterSetName = 'Fresh')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Existing')] [string] $FleetSource,
    [Parameter(Mandatory, ParameterSetName = 'Existing')] [string] $FleetBindings,
    [string] $BuildDirectory = 'builds/phase10-client',
    [ValidatePattern('^[A-Za-z0-9_-]{1,64}$')] [string] $Name = 'fleet'
)
$ErrorActionPreference = 'Stop'
$forge = (Resolve-Path (Join-Path $BuildDirectory 'tools/forge/map/kinetik-forge-map.exe')).Path
$destination = Join-Path $PSScriptRoot "../../temp/phase10/benchmark/$Name"
$package = Join-Path $destination 'package'
if (Test-Path -LiteralPath $destination) { throw 'Use a new benchmark name to preserve previous results' }
$null = New-Item -ItemType Directory -Path $destination
if ($PSCmdlet.ParameterSetName -eq 'Fresh') {
    $fleet = & (Join-Path $PSScriptRoot 'build-btr-fleet.ps1') -BuildDirectory $BuildDirectory `
        -PackageDirectory (Join-Path $destination 'fleet') -PassThru
    $FleetSource = $fleet.FleetSource
    $FleetBindings = $fleet.FleetBindings
}
$source = Get-Content -Raw -LiteralPath (Join-Path $FleetSource 'fleet.scene.json') | ConvertFrom-Json -Depth 32
$bindings = Get-Content -LiteralPath $FleetBindings
$templates = @{}
foreach ($item in $source.entities) { $templates.Add($item.id, $item) }
$parts = [Collections.Generic.List[string]]::new()
$entities = [Collections.Generic.List[object]]::new()

function Copy-BenchmarkEntity($Template, [string] $Id, [double] $X, [double] $Z) {
    $copy = $Template | ConvertTo-Json -Depth 16 -Compress | ConvertFrom-Json
    $copy.id = $Id
    $pose = $copy.components | Where-Object type -eq 'kinetik.transform'
    $pose.position[0] = $X
    $pose.position[2] = $Z
    $entities.Add($copy)
    return $pose
}

function Get-BenchmarkId([int] $Number) {
    return '9d7417d0-9ce3-4793-83be-{0:d12}' -f $Number
}

# Network IDs 1..16 are chassis, 17..24 are gates. Reuse the normalized
# transforms, suspension geometry and validated art from the two-seat scene.
foreach ($seat in 1..16) {
    $body = $templates[(Get-BenchmarkId (1 + ($seat - 1) % 2))]
    $position = $body.components[0].position
    $x = ((($seat - 1) % 8) - 3.5) * 4
    # Leave the second row 13 metres to steer both ways and straighten before reversing.
    $z = if ($seat -le 8) { 1.88 } else { 15.0 }
    $id = Get-BenchmarkId $seat
    $null = Copy-BenchmarkEntity $body $id $x $z
    foreach ($binding in $bindings) {
        if ($binding -cnotmatch '^([0-9a-f-]{36}):([0-9a-f-]{36}):([a-z-]+)$') { throw 'Invalid fleet part' }
        if ($Matches[2] -ne $body.id) { continue }
        $part = $templates[$Matches[1]]
        if (!$part) { throw 'Part missing from BTR source' }
        $offset = $part.components[0].position
        $partId = 'ba97bdbc-aaf4-4a85-8752-{0:d12}' -f ($parts.Count + 1)
        $null = Copy-BenchmarkEntity $part $partId ($x + $offset[0] - $position[0]) ($z + $offset[2] - $position[2])
        $parts.Add("${partId}:${id}:$($Matches[3])")
    }
}
if ($parts.Count -ne 160) { throw 'Expected eight pairs of complete BTR models' }
foreach ($lane in 0..7) {
    $gate = Copy-BenchmarkEntity $templates[(Get-BenchmarkId 3)] (Get-BenchmarkId (17 + $lane)) (($lane - 3.5) * 4) 0
    $gate.scale[0] = 3.92
}
$floor = Copy-BenchmarkEntity $templates[(Get-BenchmarkId 5)] (Get-BenchmarkId 25) 0 -5
$floor.scale[0] = 36
foreach ($line in 0..8) {
    $null = Copy-BenchmarkEntity $templates[(Get-BenchmarkId 6)] (Get-BenchmarkId (26 + $line)) (($line - 4) * 4) -5
}
foreach ($index in 22..25) {
    $wall = $templates[(Get-BenchmarkId $index)]
    $pos = $wall.components[0].position
    $pose = Copy-BenchmarkEntity $wall (Get-BenchmarkId (13 + $index)) ([Math]::Sign($pos[0]) * 17.8) $pos[2]
    if ($pos[0] -eq 0) { $pose.scale[0] = 36 }
}
# Keep the original driving surface and all network IDs. The surrounding
# square is visual only and uses the same PBR resources as the Studio map.
$assets = Join-Path $destination 'assets'
$art = Join-Path $PSScriptRoot '../../assets/btr/map/steel-carnival-1889/assets'
$null = New-Item -ItemType Directory -Path $assets
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $FleetSource 'assets') -Force) {
    if ($file.LinkType -or $file.PSIsContainer) { throw 'Expected flat fleet assets without links' }
    Copy-Item -LiteralPath $file.FullName -Destination $assets
}
$surfaces = New-Item -ItemType Directory -Path (Join-Path $assets 'surfaces')
foreach ($texture in Get-ChildItem -LiteralPath "$art/surfaces" -Filter '*.png' -File) {
    Copy-Item -LiteralPath $texture.FullName -Destination $surfaces.FullName
}
$models = @{}
function Add-SquareModel([string] $Model, [double] $X, [double] $Y, [double] $Z) {
    if (!$models.ContainsKey($Model)) {
        foreach ($suffix in '.gltf', '.bin', '.gltf.asset.meta') {
            Copy-Item -LiteralPath "$art/$Model$suffix" -Destination $assets
        }
        $models[$Model] = (Get-Content -Raw -LiteralPath "$assets/$Model.gltf.asset.meta" | ConvertFrom-Json).id
    }
    $entities.Add(@{
        id = 'ca97bdbc-aaf4-4a85-8752-{0:d12}' -f $entities.Count
        components = @(
            @{ type = 'kinetik.transform'; version = 1; parent = $null; position = @($X,$Y,$Z)
               rotation = @(0,0,0,1); scale = @(1,1,1) }
            @{ type = 'kinetik.mesh'; version = 1; asset = $models[$Model] }
        )
    })
}
Add-SquareModel court-80-44 0 -0.55 -27
Add-SquareModel court-80-44 0 -0.55 17
Add-SquareModel clock 0 10.95 -41
foreach ($side in -1,1) {
    Add-SquareModel mansard ($side * 17) 9.45 -41
    Add-SquareModel kiosk ($side * 29) 2.95 -24
    foreach ($z in -29,-19,-9,1,11,21) {
        Add-SquareModel tree ($side * 25) 2.75 $z
        Add-SquareModel lamp-flag ($side * 19) -0.05 $z
        Add-SquareModel parterre ($side * 22) 0.95 $z
    }
}
$source.sceneId = '27700a4d-6615-43c1-8649-1cfee410ef17'
$source.entities = $entities.ToArray()
$path = Join-Path $destination 'benchmark.scene.json'
$source | ConvertTo-Json -Depth 16 | Set-Content -LiteralPath $path -Encoding utf8NoBOM
& $forge $path $assets $package
if ($LASTEXITCODE) { throw "Benchmark package compilation failed ($LASTEXITCODE)" }
$parts | Set-Content -LiteralPath (Join-Path $package 'vehicle-parts.txt') -Encoding utf8NoBOM
Write-Host "Benchmark package $package"
