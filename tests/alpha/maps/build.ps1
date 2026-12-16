#Requires -Version 7.3
[CmdletBinding(DefaultParameterSetName = 'Fresh')]
param(
    [string] $BuildDirectory = 'builds/phase10-client',
    [string] $OutputDirectory = 'temp/phase14/maps',
    [ValidateSet(2, 12, 14, 16)] [int] $Players = 16,
    [switch] $Stress32,
    [switch] $SwapLanes,
    [Parameter(Mandatory, ParameterSetName = 'Existing')] [string] $FleetSource,
    [Parameter(Mandatory, ParameterSetName = 'Existing')] [string] $FleetBindings
)

$ErrorActionPreference = 'Stop'
$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
$forge = (Resolve-Path -LiteralPath (Join-Path $build 'tools/forge/map/kinetik-forge-map.exe')).Path
$root = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../../..')).Path
$maps = Join-Path $root 'assets/btr/map/steel-carnival-1889'
$vehicle = Join-Path $root 'tests/vehicle'
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
if (Test-Path -LiteralPath $output) { throw 'Use a new output directory to preserve existing packages' }
if ($Stress32 -and $Players -ne 16) { throw 'Stress32 requires the full 16-seat front rows' }
if ($SwapLanes -and ($Players -ne 16 -or $Stress32)) { throw 'SwapLanes requires exactly eight pairs' }
$work = Join-Path $root "temp/phase14/forge-$([guid]::NewGuid().ToString('N'))"
$null = New-Item -ItemType Directory -Path $work
if ($PSCmdlet.ParameterSetName -eq 'Fresh') {
    $source = & (Join-Path $vehicle 'build-btr-fleet.ps1') -BuildDirectory $build `
        -PackageDirectory (Join-Path $work 'fleet') -PassThru
    $FleetSource, $FleetBindings = $source.FleetSource, $source.FleetBindings
}

$assets = Join-Path $work 'assets'
Copy-Item -LiteralPath (Join-Path $maps 'assets') -Destination $assets -Recurse
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $FleetSource 'assets')) {
    if ($file.PSIsContainer -or $file.LinkType -or (Test-Path -LiteralPath (Join-Path $assets $file.Name))) {
        throw "Expected unique regular fleet asset: $($file.Name)"
    }
    Copy-Item -LiteralPath $file.FullName -Destination $assets
}
$models = @{}
foreach ($file in Get-ChildItem -LiteralPath $assets -Filter '*.gltf.asset.meta' -File) {
    $name = $file.Name.Substring(0, $file.Name.Length - '.gltf.asset.meta'.Length)
    $models.Add($name, (Get-Content -LiteralPath $file.FullName -Raw -Encoding utf8 | ConvertFrom-Json).id)
}

$templates = @{}
$fleet = Get-Content -LiteralPath (Join-Path $FleetSource 'fleet.scene.json') -Raw -Encoding utf8 | ConvertFrom-Json
foreach ($entity in $fleet.entities) { $templates.Add($entity.id, $entity) }
$profiles = (Get-Content -LiteralPath "$vehicle/fleet.lineup.json" -Raw -Encoding utf8 | ConvertFrom-Json).vehicles
$attachments = @{}
foreach ($profile in $profiles) { $attachments.Add($profile.entity, [Collections.Generic.List[object]]::new()) }
foreach ($line in Get-Content -LiteralPath $FleetBindings -Encoding utf8) {
    if ($line -cnotmatch '^([0-9a-f-]{36}):([0-9a-f-]{36}):([a-z-]+)$' -or
        !$templates.ContainsKey($Matches[1]) -or !$attachments.ContainsKey($Matches[2])) {
        throw 'Invalid chassis attachment'
    }
    $attachments[$Matches[2]].Add(@{ Template = $templates[$Matches[1]]; Role = $Matches[3] })
}

function Get-ActorId([int] $Number) {
    # Forge sorts UUIDs before assigning one-based network IDs.
    return '00000100-9ce3-4793-83be-{0:d12}' -f $Number
}

function Copy-Data($Value) {
    return $Value | ConvertTo-Json -Depth 16 -Compress | ConvertFrom-Json
}

function Add-Vehicle([int] $Seat, [int] $Kind, [double] $X, [double] $Z) {
    $profile = Copy-Data $profiles[$Kind]
    $template = $templates[$profile.entity]
    $origin = $template.components[0]
    if ($origin.rotation[3] -ne 1) { throw 'Build the fleet in its neutral orientation without -Duel' }
    $id = Get-ActorId $Seat
    $body = Copy-Data $template
    $body.id = $id
    $pose = $body.components[0]
    $pose.position = @($X, $origin.position[1], $Z)
    $direction = [Math]::Sign($Z)
    if ($direction -lt 0) { $pose.rotation = @(0, 1, 0, 0) }
    $entities.Add($body)
    foreach ($attachment in $attachments[$profile.entity]) {
        $part = Copy-Data $attachment.Template
        $part.id = 'ba97bdbc-aaf4-4a85-8752-{0:d12}' -f ($bindings.Count + 1)
        $p = $part.components[0]
        $p.rotation = $pose.rotation
        foreach ($axis in 0,2) {
            $p.position[$axis] = $pose.position[$axis] + $direction * ($p.position[$axis] - $origin.position[$axis])
        }
        $entities.Add($part)
        $bindings.Add("$($part.id):${id}:$($attachment.Role)")
    }
    $profile.entity = $id
    $profile.name += " $Seat"
    $roster.Add($profile)
}

function Add-Model {
    param([string] $Model, [double] $X, [double] $Y, [double] $Z,
          [double[]] $Box, [double[]] $Scale = @(1,1,1), [int] $Turn = 0, [int] $Segment = 0)
    if (!$models.ContainsKey($Model)) { throw "Unknown map model $Model" }
    $angle = $Turn * [Math]::PI / 4
    $id = if ($Segment) { Get-ActorId $Segment } else { 'cd4b72b0-d67a-4d5d-91cd-{0:d12}' -f $entities.Count }
    $components = @(
        @{ type = 'kinetik.transform'; version = 1; parent = $null; position = @($X,$Y,$Z)
           rotation = @(0, [Math]::Sin($angle), 0, [Math]::Cos($angle)); scale = $Scale }
        @{ type = 'kinetik.name'; version = 1; name = "$Model $($entities.Count)" }
        @{ type = 'kinetik.mesh'; version = 1; asset = $models[$Model] }
    )
    if ($Box) { $components += @{ type = 'kinetik.box_collider'; version = 1; halfExtents = $Box } }
    if ($Segment) {
        $components += @{ type = 'kinetik.destructible_segment'; version = 1; health = 100; debrisCount = 8 }
    }
    $entities.Add(@{ id = $id; components = $components })
}

function Add-Depot([double[]] $Lanes, [int] $Seats) {
    Add-Model court-144-122 0 -0.5 0 -Box 72,0.5,61
    # Four train sheds, with the central doors aligned to the eight sight lines.
    for ($i=0; $i -lt $Lanes.Count; ++$i) {
        Add-Model door $Lanes[$i] 3 0 -Scale 0.5,0.75,1 -Box 8.3,4,0.325 -Segment ($Seats+1+$i)
    }
    foreach ($x in -27,-9,9,27) { Add-Model depot $x 11 0 -Box 9,3,9 }
    foreach ($side in -1,1) {
        foreach ($x in -36,-18,0,18,36) { Add-Model pier $x 5.5 ($side*8) -Box 0.35,5.5,0.6 }
        foreach ($x in -54,-18,18,54) { Add-Model mill $x 8 ($side*68) -Turn (1-$side) }
        Add-Model boundary-y 0 2 ($side*60) -Scale 1.12,1,1 -Box 64.5,2,1 -Turn (1-$side)
        Add-Model boundary-y ($side*71) 2 0 -Scale 0.95,1,1 -Box 64.5,2,1 -Turn $side
        Add-Model voie 0 0.01 ($side*37) -Scale 0.96,1,1
        Add-Model clock 0 11 ($side*65) -Turn (1-$side)
        foreach ($flank in -1,1) {
            Add-Model carriage ($flank*18) 2.65 ($side*37) -Box 8.5,2.65,1.7
            Add-Model cargo ($flank*44) 1.8 ($side*16) -Box 6,1.8,2.5 -Turn 1
            Add-Model cargo ($flank*56) 1.8 ($side*29) -Box 6,1.8,2.5
            Add-Model cargo ($flank*12) 1.8 ($side*29) -Box 6,1.8,2.5
            Add-Model customs ($flank*42) 3 ($side*47) -Box 8.5,3,4.5 -Turn (1-$side)
            Add-Model lamp-flag ($flank*36) 0 ($side*29) -Box 0.35,4,0.35
            Add-Model tank ($flank*60) 6 ($side*10) -Box 7.5,6,7.5
            Add-Model mill ($flank*81) 8 ($side*22) -Turn $flank
        }
        Add-Model wall ($side*44) 1.25 0 -Box 6,1.25,1
        Add-Model mill ($side*81) 8 0 -Turn $side
    }
    Add-Model zeppelin -45 48 20 -Turn 1
}

function Build-Arena([string] $Key, [string] $Name, [string] $MapId, [int] $Count) {
    $entities = [Collections.Generic.List[object]]::new()
    $bindings = [Collections.Generic.List[string]]::new()
    $roster = [Collections.Generic.List[object]]::new()
    $terraces = $Key -eq 'terrasses'
    if ($terraces) {
        $scene = Get-Content -LiteralPath "$maps/maps/terrasses.scene.json" -Raw -Encoding utf8 | ConvertFrom-Json
        $entities.AddRange([object[]] $scene.entities)
        $lanes = -42,-22,-16,-10,10,16,22,42
        for ($i=0; $i -lt 8; ++$i) {
            Add-Model glass-wall $lanes[$i] 2 0 -Scale 0.37,0.5,1 -Box 6.8,4,0.325 -Segment ($Count+1+$i)
        }
    } else {
        $lanes = 0..7 | ForEach-Object { ($_ - 3.5)*9 }
        Add-Depot $lanes $Count
    }
    $selected = switch ($Count) {
        2 { 3 }
        12 { 0,1,2,5,6,7 }
        14 { 0,1,2,3,5,6,7 }
        default { 0..7 }
    }
    for ($pair = 0; $pair -lt $Count/2; ++$pair) {
        $lane = @($selected)[$pair % 8]
        if ($SwapLanes) { $lane = $lane -bxor 1 }
        $x = $lanes[$lane]
        $z = if ($pair -ge 8) { 23 } elseif ($terraces) { 12 } else { 15 }
        Add-Vehicle (2*$pair+1) ($pair % 2) $x $z
        Add-Vehicle (2*$pair+2) ($Count -eq 2 ? 1 : ($pair % 2)) $x (-$z)
    }
    $scene = @{ schemaVersion = 1; sceneId = $MapId; entities = $entities.ToArray() }
    $path = Join-Path $work "$Key.scene.json"
    $scene | ConvertTo-Json -Depth 16 | Set-Content -LiteralPath $path -Encoding utf8NoBOM
    $package = Join-Path $work $Key
    $result = & $forge $path $assets $package
    if ($LASTEXITCODE -or $result -cnotmatch '^revision=([0-9a-f]{64})$') { throw "Forge failed on $Key" }
    $revision = $Matches[1]
    $parts = Join-Path $package 'vehicle-parts.txt'
    $bindings | Set-Content -LiteralPath $parts -Encoding utf8NoBOM
    $partsHash = (Get-FileHash -LiteralPath $parts -Algorithm SHA256).Hash.ToLowerInvariant()
    [ordered]@{ version=1; vehicles=$roster.ToArray() } | ConvertTo-Json -Depth 8 |
        Set-Content -LiteralPath "$package/lineup.json" -Encoding utf8NoBOM
    $segments = @($entities | Where-Object { $_.components.type -contains 'kinetik.destructible_segment' }).Count
    [ordered]@{ id=$Key; name=$Name; mapId=$MapId; revision=$revision; players=$Count; segments=$segments
        partsSha256=$partsHash } |
        ConvertTo-Json | Set-Content -LiteralPath "$package/map.json" -Encoding utf8NoBOM
    Write-Host "$Key $revision ($Count seats, $segments segments)"
}

Build-Arena 'depot' 'Грузовое депо' 'f0935a60-c2d2-4d11-ad2d-16324f91a341' $Players
Build-Arena 'terrasses' 'Стальной карнавал · Террасы Парижа' 'af2ca95d-cf78-4144-af92-a38bb5a43b43' $Players
if ($Stress32) { Build-Arena 'depot32' 'Грузовое депо · Нагрузка' '46bc9929-9071-4100-b265-1a5e3a102f6d' 32 }
$null = New-Item -ItemType Directory -Path $output
foreach ($key in 'depot','terrasses','depot32') {
    $package = Join-Path $work $key
    if (Test-Path -LiteralPath $package) { Move-Item -LiteralPath $package -Destination $output }
}
