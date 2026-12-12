#Requires -Version 7.3
param(
    [Parameter(Mandatory)]
    [string] $BuildDirectory,
    [Parameter(Mandatory)]
    [string] $PackageDirectory
)

$ErrorActionPreference = 'Stop'
$forge = Join-Path $BuildDirectory 'tools/forge/map/kinetik-forge-map.exe'
$output = Join-Path $PSScriptRoot '../../temp/phase8/load'
$null = New-Item -ItemType Directory -Force -Path $output
$scene = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'session.scene.json') | ConvertFrom-Json
# Keep the driver's UUID first among kinematic bodies. Populate the entire
# snapshot even when the other participants only observe the passage.
$body = $scene.entities[1] | ConvertTo-Json -Depth 12
foreach ($index in 1..15) {
    $actor = $body | ConvertFrom-Json
    $actor.id = 'ef559879-46ee-4180-988c-{0:d12}' -f $index
    $actor.components[0].position = @((($index % 5) * 2), 0, (2 + [Math]::Floor($index / 5) * 2))
    $scene.entities += $actor
}
$source = Join-Path $output 'full.scene.json'
$scene | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $source -Encoding utf8NoBOM
& $forge $source (Join-Path $PSScriptRoot '../assets') $PackageDirectory
if ($LASTEXITCODE) { throw "Forge exited with code $LASTEXITCODE" }
