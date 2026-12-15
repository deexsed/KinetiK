#Requires -Version 7.3
param(
    [Parameter(Mandatory)] [string] $BuildDirectory,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [switch] $Teams
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'fleet-session.ps1')

$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
$forge = (Resolve-Path -LiteralPath (Join-Path $build 'tools/forge/map/kinetik-forge-map.exe')).Path
$map = Join-Path $PSScriptRoot '../../assets/btr/map/steel-carnival-1889'
$run = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$assets = Join-Path $run 'assets'
$package = Join-Path $run 'package'
$null = New-Item -ItemType Directory -Path $run

$fleetPackage = Join-Path $run 'fleet'
$vehicleSource = & (Join-Path $PSScriptRoot 'build-btr-fleet.ps1') -BuildDirectory $build `
    -PackageDirectory $fleetPackage -Duel -PassThru
$parts = @(Get-FleetParts $fleetPackage)
# Place the two hulls 28 metres apart in the east lane, between walls at Z = +/-18.
$offsets = @{ $fleet[1] = 7; $fleet[3] = -7 }
$bindings = [Collections.Generic.List[string]]::new()
$copies = @{ $fleet[1] = $teamFleet[5]; $fleet[3] = $teamFleet[7] }
for ($i = 1; $i -lt $parts.Count; $i += 2) {
    $part, $owner, $role = $parts[$i] -split ':'
    if ($owner -notin @($fleet[1], $fleet[3])) { throw "Unknown vehicle for part $part" }
    $offsets.Add($part, $offsets[$owner])
    $bindings.Add($parts[$i])
    if ($Teams) {
        $id = 'c0917cab-4022-44e3-a1a1-{0:d12}' -f $i
        $copies.Add($part, $id)
        $bindings.Add("${id}:$($copies[$owner]):$role")
    }
}
$vehicleScene = Get-Content -Raw -LiteralPath (Join-Path $vehicleSource.FleetSource 'fleet.scene.json') | ConvertFrom-Json
$vehicles = @($vehicleScene.entities | Where-Object { $offsets.ContainsKey($_.id) })
if ($vehicles.Count -ne $offsets.Count) { throw 'Missing BTR chassis or model part in the fleet scene' }

# Move both facing spawns sideways into the clear lane east of the pavilion.
# Translate the chassis and their detached visual pieces together.
foreach ($vehicle in $vehicles) {
    $pose = $vehicle.components | Where-Object type -eq 'kinetik.transform'
    $pose.position[0] += 18.5
    $pose.position[2] += $offsets[$vehicle.id]
}
if ($Teams) {
    # Reuse mesh assets. Each instance has its own UUID and chassis binding.
    $secondLane = $vehicles | ConvertTo-Json -Depth 12 | ConvertFrom-Json
    foreach ($vehicle in $secondLane) {
        $vehicle.id = $copies[$vehicle.id]
        $pose = $vehicle.components | Where-Object type -eq 'kinetik.transform'
        $pose.position[0] += 3
    }
    foreach ($vehicle in $vehicles) {
        $pose = $vehicle.components | Where-Object type -eq 'kinetik.transform'
        $pose.position[0] -= 3
    }
    $vehicles += $secondLane
}
$scene = Get-Content -Raw -LiteralPath (Join-Path $map 'maps/terrasses.scene.json') | ConvertFrom-Json
$scene.entities += $vehicles
$source = Join-Path $run 'terrasses-bots.scene.json'
$scene | ConvertTo-Json -Depth 16 | Set-Content -LiteralPath $source -Encoding utf8NoBOM

Copy-Item -LiteralPath (Join-Path $map 'assets') -Destination $assets -Recurse
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $vehicleSource.FleetSource 'assets') -File) {
    $destination = Join-Path $assets $file.Name
    if (Test-Path -LiteralPath $destination) { throw "Duplicate map and fleet asset file $($file.Name)" }
    Copy-Item -LiteralPath $file.FullName -Destination $destination
}
& $forge $source $assets $package | Out-Host
if ($LASTEXITCODE) { throw "Bot map compilation failed ($LASTEXITCODE)" }

$bindings | Set-Content -LiteralPath (Join-Path $package 'vehicle-parts.txt') -Encoding utf8NoBOM
Write-Output $package
