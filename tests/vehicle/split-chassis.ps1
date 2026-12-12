#Requires -Version 7.3
# Split one untransformed Blender M0 chassis side into static and rotating parts.
# Output offsets are relative to the original plug in metres, front (-Z) first.
using namespace System.Collections.Generic
using namespace System.Numerics
using namespace System.IO

param(
    [Parameter(Mandatory)] [string] $Source,
    [Parameter(Mandatory)] [string] $OutputDirectory
)

$ErrorActionPreference = 'Stop'
$file = Get-Item -LiteralPath $Source
if ($file.Name -cnotmatch '^(4x4|sprint)-m0-(left|right)\.gltf$' -or $file.Length -gt 1MB -or
    $file.LinkType -or -not [BitConverter]::IsLittleEndian) {
    throw 'Expected a local 4x4 or sprint M0 chassis side on a little-endian host'
}
$expectedWheels = if ($Matches[1] -eq '4x4') { 2 } else { 5 }
$stem = $file.BaseName
$sourceModel = Get-Content -LiteralPath $file.FullName -Raw -Encoding utf8 | ConvertFrom-Json -AsHashtable -Depth 32
if ($sourceModel.asset.version -cne '2.0' -or $sourceModel.scene -ne 0 -or $sourceModel.scenes.Count -ne 1 -or
    $sourceModel.scenes[0].nodes.Count -ne 1 -or $sourceModel.scenes[0].nodes[0] -ne 0 -or $sourceModel.nodes.Count -ne 1 -or
    $sourceModel.nodes[0].mesh -ne 0 -or $sourceModel.nodes[0].Keys.Where({ $_ -notin 'name','mesh' }).Count -or
    $sourceModel.meshes.Count -ne 1 -or $sourceModel.meshes[0].primitives.Count -notin (1..32) -or
    $sourceModel.buffers.Count -ne 1 -or $sourceModel.buffers[0].uri -cne "$stem.bin" -or
    $sourceModel.images -or $sourceModel.textures -or $sourceModel.animations -or $sourceModel.extensionsRequired) {
    throw "Unsupported chassis layout in $stem"
}
$binary = Get-Item -LiteralPath (Join-Path $file.DirectoryName "$stem.bin")
if ($binary.LinkType -or $binary.Length -gt 4MB -or $binary.Length -ne $sourceModel.buffers[0].byteLength) {
    throw "Invalid buffer for $stem"
}
$data = [File]::ReadAllBytes($binary.FullName)

function Read-ChassisArray($Id, [string] $Shape, [int] $Channels) {
    if ($Id -isnot [long] -or $Id -lt 0 -or $Id -ge $sourceModel.accessors.Count) { throw "Invalid accessor $Id" }
    $a = $sourceModel.accessors[$Id]
    if ($a.bufferView -isnot [long] -or $a.bufferView -lt 0 -or $a.bufferView -ge $sourceModel.bufferViews.Count) {
        throw "Invalid buffer view $Id"
    }
    $view = $sourceModel.bufferViews[$a.bufferView]
    $indices = $Shape -eq 'SCALAR'
    $format = if ($indices) { 5123 } else { 5126 }
    $width = if ($indices) { 2 } else { 4 }
    $offset = $view.byteOffset ?? 0L
    if ($a.type -cne $Shape -or $a.componentType -ne $format -or $a.sparse -or $a.normalized -or
        $offset -isnot [long] -or $a.count -isnot [long] -or $view.byteLength -isnot [long] -or
        $a.byteOffset -or $view.byteStride -or $view.buffer -ne 0 -or $a.count -le 0 -or $a.count -gt 65535 -or
        $view.byteLength -ne $a.count * $Channels * $width -or $offset -lt 0 -or $offset % $width -or
        $offset -gt $data.Length - $view.byteLength) {
        throw "Invalid packed accessor $Id in $stem"
    }
    $array = if ($indices) { ,([ushort[]]::new($a.count)) } else { ,([float[]]::new($a.count * $Channels)) }
    [Buffer]::BlockCopy($data, $offset, $array, 0, $view.byteLength)
    if (-not $indices) {
        foreach ($value in $array) {
            if (-not [float]::IsFinite($value)) { throw "Nonfinite attribute in accessor $Id" }
        }
    }
    return ,$array
}

# Weld positions only for component discovery. Distinct UVs, normals and
# original indices remain intact across seams and material boundaries.
function Get-ChassisIslands($Primitive) {
    $positions = $Primitive.Position
    $indices = $Primitive.Indices
    $count = $positions.Length / 3
    $weld = [Dictionary[Vector3,int]]::new()
    $parent = [int[]]::new($count)
    $points = [Vector3[]]::new($count)
    for ($i = 0; $i -lt $count; ++$i) {
        $v = [Vector3]::new($positions[3*$i], $positions[3*$i+1], $positions[3*$i+2])
        $points[$i] = $v
        $key = [Vector3]::new([Math]::Round($v.X,5), [Math]::Round($v.Y,5), [Math]::Round($v.Z,5))
        [void] $weld.TryAdd($key, $i)
        $parent[$i] = $weld[$key]
    }
    for ($i = 0; $i -lt $indices.Length; ++$i) {
        $root = [int]$indices[$i]
        if ($root -ge $count) { throw "Out-of-range vertex index in $stem" }
        while ($root -ne $parent[$root]) {
            $parent[$root] = $parent[$parent[$root]]
            $root = $parent[$root]
        }
        if ($i % 3 -eq 0) { $first = $root } else { $parent[$root] = $first }
    }
    $groups = [ordered]@{}
    for ($i = 0; $i -lt $indices.Length; $i += 3) {
        $root = [int]$indices[$i]
        while ($root -ne $parent[$root]) { $root = $parent[$root] }
        $key = [string]$root
        if (-not $groups.Contains($key)) {
            $groups[$key] = @{
                Primitive = $Primitive
                Indices = [List[ushort]]::new()
                Points = [HashSet[Vector3]]::new()
                Min = $points[$root]
                Max = $points[$root]
            }
        }
        $group = $groups[$key]
        for ($j = $i; $j -lt $i+3; ++$j) {
            $group.Indices.Add($indices[$j])
            $point = $points[$indices[$j]]
            if ($group.Points.Add($point)) {
                $group.Min = [Vector3]::Min($group.Min, $point)
                $group.Max = [Vector3]::Max($group.Max, $point)
            }
        }
    }
    foreach ($group in $groups.Values) {
        $group.Center = ($group.Min + $group.Max) * 0.5
        $group.Size = $group.Max - $group.Min
        $group
    }
}

$indexCount = 0
$islands = @(foreach ($p in $sourceModel.meshes[0].primitives) {
    if (($p.mode ?? 4) -ne 4 -or $p.targets -or $p.extensions -or $p.attributes.Count -ne 3 -or
        $p.material -isnot [long] -or $p.material -lt 0 -or $p.material -ge $sourceModel.materials.Count -or
        $null -eq $p.attributes.POSITION -or $null -eq $p.attributes.NORMAL -or $null -eq $p.attributes.TEXCOORD_0) {
        throw "Invalid chassis primitive in $stem"
    }
    $primitive = @{
        Material = $sourceModel.materials[$p.material]
        Position = Read-ChassisArray $p.attributes.POSITION 'VEC3' 3
        Normal = Read-ChassisArray $p.attributes.NORMAL 'VEC3' 3
        UV = Read-ChassisArray $p.attributes.TEXCOORD_0 'VEC2' 2
        Indices = Read-ChassisArray $p.indices 'SCALAR' 1
    }
    if ($primitive.Indices.Length % 3 -or $primitive.Position.Length -ne $primitive.Normal.Length -or
        $primitive.UV.Length * 3 -ne $primitive.Position.Length * 2) { throw 'Mismatched attribute counts' }
    $indexCount += $primitive.Indices.Length
    Get-ChassisIslands $primitive
})

# The largest repeated circular shells in the YZ plane define the axles.
# A circular silhouette needs both a square projection and no diagonal corners.
$shells = @(foreach ($island in $islands) {
    $size = $island.Size
    if ([Math]::Abs($size.Y - $size.Z) -gt 0.00001 -or $size.X -lt $size.Y / 2 -or $size.Y -le 0) { continue }
    $radius = $size.Y / 2
    $circular = $true
    foreach ($point in $island.Points) {
        $d = $point - $island.Center
        if ($d.Y*$d.Y + $d.Z*$d.Z -gt ($radius + 0.00001)*($radius + 0.00001)) { $circular = $false; break }
    }
    if ($circular) { $island }
})
$diameter = ($shells.Size.Y | Measure-Object -Maximum).Maximum
$wheels = @($shells | Where-Object { [Math]::Abs($_.Size.Y - $diameter) -lt 0.00001 } | Sort-Object { $_.Center.Z })
if ($wheels.Count -ne $expectedWheels) { throw "Unexpected wheel geometry in $stem ($($wheels.Count) axes)" }

$parts = @(foreach ($wheel in $wheels) {
    @{ Center = $wheel.Center; Radius = 0.0; Shell = $wheel; Groups = [ordered]@{} }
})
$side = @{ Center = [Vector3]::Zero; Radius = 0.0; Groups = [ordered]@{} }
foreach ($island in $islands) {
    $owner = $side
    foreach ($part in $parts) {
        if ($island.Size.Z -gt $diameter + 0.00001 -or $island.Size.Y -gt $diameter + 0.00001 -or
            [Math]::Abs($island.Center.Z - $part.Center.Z) -gt $diameter) { continue }
        $near = [double]::PositiveInfinity
        $far = 0.0
        foreach ($point in $island.Points) {
            $d = $point - $part.Center
            $r = [Math]::Sqrt($d.Y*$d.Y + $d.Z*$d.Z)
            $near = [Math]::Min($near, $r)
            $far = [Math]::Max($far, $r)
        }
        # Include concentric hubs and fasteners. Projecting tread blocks must
        # intersect the tire and fit within its axial tread width. Fenders,
        # support struts and the outer track belt remain with the static side.
        $radius = $diameter / 2 + 0.00001
        $tread = $near -le $radius -and $island.Min.X -ge $part.Shell.Min.X -and $island.Max.X -le $part.Shell.Max.X
        if ($far -le $radius -or $tread) {
            if ($owner -ne $side) { throw 'A connected component spans multiple wheels' }
            $owner = $part
            $part.Radius = [Math]::Max($part.Radius, $far)
        }
    }
    $primitive = $island.Primitive
    if (-not $owner.Groups.Contains($primitive)) { $owner.Groups[$primitive] = [List[ushort]]::new() }
    $owner.Groups[$primitive].AddRange($island.Indices)
}

function Add-ChassisArray([Array] $Values, [int] $Count, [string] $Shape) {
    while ($stream.Position % 4) { $stream.WriteByte(0) }
    $length = [Buffer]::ByteLength($Values)
    $raw = [byte[]]::new($length)
    [Buffer]::BlockCopy($Values, 0, $raw, 0, $length)
    $index = $model.accessors.Count
    $indices = $Shape -eq 'SCALAR'
    $model.bufferViews += [ordered]@{
        buffer = 0; byteOffset = $stream.Position; byteLength = $length
        target = if ($indices) { 34963 } else { 34962 }
    }
    $model.accessors += [ordered]@{
        bufferView = $index; count = $Count; type = $Shape
        componentType = if ($indices) { 5123 } else { 5126 }
    }
    $stream.Write($raw, 0, $length)
    return $index
}

function Export-ChassisPart($Part, [int] $Index) {
    $name = if ($Index -lt 0) { "$stem-side" } else { "$stem-wheel-$Index" }
    $mesh = [ordered]@{ name = $name; primitives = @() }
    $model = [ordered]@{
        asset = @{version = '2.0'}
        scene = 0; scenes = @(@{nodes = @(0)}); nodes = @([ordered]@{name = $name; mesh = 0})
        materials = @(); meshes = @($mesh); accessors = @(); bufferViews = @()
    }
    $triangles = 0
    $stream = [MemoryStream]::new()
    try {
        foreach ($primitive in $Part.Groups.Keys) {
            $sourceIndices = $Part.Groups[$primitive]
            $indices = [ushort[]]::new($sourceIndices.Count)
            $remap = [Dictionary[ushort,ushort]]::new()
            for ($i = 0; $i -lt $indices.Length; ++$i) {
                $old = $sourceIndices[$i]
                [void] $remap.TryAdd($old, $remap.Count)
                $indices[$i] = $remap[$old]
            }
            $triangles += $indices.Length / 3
            $positions = [float[]]::new(3 * $remap.Count)
            $normals = [float[]]::new($positions.Length)
            $uv = [float[]]::new(2 * $remap.Count)
            $min = [Vector3]::new([float]::PositiveInfinity)
            $max = [Vector3]::new([float]::NegativeInfinity)
            foreach ($old in $remap.Keys) {
                $new = $remap[$old]
                $pos = $primitive.Position
                $p = [Vector3]::new($pos[3*$old], $pos[3*$old+1], $pos[3*$old+2]) - $Part.Center
                $p.CopyTo($positions, 3*$new)
                $min = [Vector3]::Min($min, $p)
                $max = [Vector3]::Max($max, $p)
                [Array]::Copy($primitive.Normal, 3*$old, $normals, 3*$new, 3)
                [Array]::Copy($primitive.UV, 2*$old, $uv, 2*$new, 2)
            }
            $position = Add-ChassisArray $positions $remap.Count 'VEC3'
            $model.accessors[$position].min = @($min.X, $min.Y, $min.Z)
            $model.accessors[$position].max = @($max.X, $max.Y, $max.Z)
            $mesh.primitives += [ordered]@{
                attributes = [ordered]@{
                    POSITION = $position
                    NORMAL = Add-ChassisArray $normals $remap.Count 'VEC3'
                    TEXCOORD_0 = Add-ChassisArray $uv $remap.Count 'VEC2'
                }
                indices = Add-ChassisArray $indices $indices.Length 'SCALAR'
                material = $model.materials.Count
            }
            $model.materials += $primitive.Material
        }
        $model.buffers = @([ordered]@{ uri = "$name.bin"; byteLength = $stream.Length })
        $pending["$name.bin"] = $stream.ToArray()
        $pending["$name.gltf"] = [Text.Encoding]::UTF8.GetBytes(($model | ConvertTo-Json -Depth 32 -Compress))
    } finally {
        $stream.Dispose()
    }
    [pscustomobject]@{
        File = "$name.gltf"; Wheel = ($Index -ge 0); Index = $Index
        Offset = [double[]]@($Part.Center.X, $Part.Center.Y, $Part.Center.Z)
        Radius = $Part.Radius; Triangles = [int]$triangles
    }
}

$pending = [ordered]@{}
$modules = @(
    if ($side.Groups.Count) { Export-ChassisPart $side -1 }
    for ($i = 0; $i -lt $parts.Count; ++$i) { Export-ChassisPart $parts[$i] $i }
)
if (($modules | Measure-Object Triangles -Sum).Sum * 3 -ne $indexCount) {
    throw "Incomplete chassis partition for $stem"
}

# Publish only after every module has been validated. Never overwrite input
# or unrelated files, and remove only files created by this invocation on failure.
$destination = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$null = [Directory]::CreateDirectory($destination)
$created = [List[string]]::new()
try {
    foreach ($name in $pending.Keys) {
        $path = Join-Path $destination $name
        $output = [File]::Open($path, [FileMode]::CreateNew, [FileAccess]::Write, [FileShare]::None)
        try {
            $created.Add($path)
            $output.Write($pending[$name], 0, $pending[$name].Length)
        } finally {
            $output.Dispose()
        }
    }
} catch {
    foreach ($path in $created) { Remove-Item -LiteralPath $path -ErrorAction Continue }
    throw
}
$modules
