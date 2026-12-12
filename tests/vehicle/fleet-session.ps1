#Requires -Version 7.3
. (Join-Path $PSScriptRoot '../network/child-process.ps1')

# Both the visible demo and headless checks use the same fleet.scene.json seats.
$fleet = @(
    '--tracked', '9d7417d0-9ce3-4793-83be-000000000001',
    '--wheeled', '9d7417d0-9ce3-4793-83be-000000000002'
)

function Start-FleetDrivers {
    Start-SessionClient 'tracked'
    Start-SessionClient 'wheeled'
}
