#Requires -Version 7.3
# Split one untransformed Blender chassis side at its authored pivots, sharing the packed vertex buffer.
# Output offsets are relative to the original plug in metres, front (-Z) first.
using namespace System.Collections.Generic
using namespace System.IO

param(
    [Parameter(Mandatory)] [string] $Source,
    [Parameter(Mandatory)] [string] $OutputDirectory
)

$ErrorActionPreference = 'Stop'
$file = Get-Item -LiteralPath $Source
if ($file.Name -cnotmatch '^(4x4|6x6|8x8|sprint|crawler)-m[0-3]-(left|right)\.gltf$' -or $file.Length -gt 1MB -or
    $file.LinkType -or -not [BitConverter]::IsLittleEndian) {
    throw 'Expected a local BTR chassis side on a little-endian host'
}
$family = $Matches[1]
$tracked = $family -in 'sprint', 'crawler'
$count = @{'4x4'=2; '6x6'=3; '8x8'=4; sprint=5; crawler=7}[$family]
$stem = $file.BaseName
$sourceModel = Get-Content -LiteralPath $file.FullName -Raw -Encoding utf8 | ConvertFrom-Json -AsHashtable -Depth 32
if ($sourceModel.asset.version -cne '2.0' -or $sourceModel.scene -ne 0 -or $sourceModel.scenes.Count -ne 1 -or
    $sourceModel.scenes[0].nodes.Count -ne 1 -or $sourceModel.scenes[0].nodes[0] -ne 0 -or $sourceModel.nodes.Count -ne 1 -or
    $sourceModel.nodes[0].mesh -ne 0 -or $sourceModel.nodes[0].Keys.Where({ $_ -notin 'name','mesh' }).Count -or
    $sourceModel.meshes.Count -ne 1 -or $sourceModel.meshes[0].primitives.Count -notin (1..96) -or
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

foreach ($p in $sourceModel.meshes[0].primitives) {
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
    foreach ($index in $primitive.Indices) {
        if (3*$index -ge $primitive.Position.Length) { throw "Invalid vertex in $stem" }
    }
}

$primitives = $sourceModel.meshes[0].primitives
$parts = $sourceModel.meshes[0].extras.driveParts
$prefix = if ($tracked) { 'Roller' } else { 'Wheel' }
$expected = @(
    for ($i=0; $i -lt $count; ++$i) { "$prefix$i" }
    if ($tracked) { 'Link'; 'Return' }
    'Frame'
)
if ($parts.Count -ne $expected.Count) { throw "Missing drive parts in $stem" }
$pending = [ordered]@{ "$stem.bin" = $data }
$cursor = 0
$modules = @(for ($i=0; $i -lt $parts.Count; ++$i) {
    $part = $parts[$i]
    if ($part.name -cne $expected[$i] -or $part.first -isnot [long] -or $part.first -ne $cursor -or
        $part.count -isnot [long] -or $part.count -lt 1 -or $part.count -gt $primitives.Count-$cursor -or
        $part.pivot.Count -ne 3) { throw "Invalid drive partition for $stem" }
    $offset = @(foreach ($v in $part.pivot) {
        if (($v -isnot [double] -and $v -isnot [long]) -or ![double]::IsFinite($v) -or [Math]::Abs($v) -gt 2) {
            throw "Invalid drive pivot in $stem"
        }
        [double]$v
    })
    $cursor += $part.count
    # The offline mesh contains the entire loop. The sandbox instances the
    # first shoe along this loop, so the static copies must not also be drawn.
    if ($part.name -ceq 'Return') { continue }
    $name = "$stem-$($part.name)"
    $sourceModel.meshes = @(@{name=$name; primitives=@($primitives[$part.first..($cursor-1)])})
    $sourceModel.nodes = @(@{name=$name; mesh=0; translation=@(foreach ($v in $offset) { -$v })})
    $pending["$name.gltf"] = [Text.Encoding]::UTF8.GetBytes(($sourceModel | ConvertTo-Json -Depth 32 -Compress))
    [pscustomobject]@{File="$name.gltf"; Name=$part.name; Offset=$offset; Index=$i}
})
if ($cursor -ne $primitives.Count) { throw "Incomplete drive partition for $stem" }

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
