#Requires -Version 7.3
param(
    [Parameter(Mandatory)]
    [string] $BuildDirectory,
    [Parameter(Mandatory)]
    [string] $PackageDirectory,
    [ValidateRange(1, 65535)]
    [int] $Port = 28820,
    [ValidateNotNullOrEmpty()]
    [string] $RemoteServer,
    [switch] $Impaired,
    [string] $OutputDirectory = (Join-Path $PSScriptRoot '../../temp/phase9/fleet')
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'fleet-session.ps1')

if (Test-Path -LiteralPath (Join-Path $PackageDirectory 'vehicle-parts.txt')) {
    $fleet[2] = Get-FleetWheeledFlag (Get-FleetParts $PackageDirectory)
}
Invoke-NetworkSession $BuildDirectory $PackageDirectory $OutputDirectory $Port $RemoteServer $Impaired -ClientFile 'kinetik-fleet-client.exe' -ServerOptions $fleet -Scenario {
    $observer = Start-SessionClient 'observer'
    Wait-SessionStage $observer 12 'role=observer ready=1'
    $tracked, $wheeled = Start-FleetDrivers
    Wait-SessionStage $tracked 12 'role=tracked ready=1'
    $invalid = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'engine/network/kinetik-invalid-client.exe')).Path
    $probes = foreach ($mode in 'occupied-vehicle', 'static-vehicle') {
        Start-SessionChild $mode $invalid @($endpoint, $clientPackage, $mode)
    }
    Wait-SessionStage $probes 15
    if ($tracked.Process.HasExited) { throw 'Driver left during vehicle admission probes' }
    Wait-SessionStage @($observer, $tracked, $wheeled) 40
    $late = Start-SessionClient 'late'
    Wait-SessionStage $late 25

    $summary.Positions = [ordered]@{}
    foreach ($peer in $tracked, $wheeled, $observer, $late) {
        $output = Read-SessionOutput $peer
        $result = @($output -split '\r?\n' -cmatch '(?:^|\s)result=passed(?:\s|$)')
        if ($result.Count -ne 1) { throw "Expected one final position report from $($peer.Role)" }
        $summary.Positions[$peer.Role] = @{
            tracked_z = Get-SessionCoordinate $result[0] 'tracked_z' $peer.Role
            wheeled_z = Get-SessionCoordinate $result[0] 'wheeled_z' $peer.Role
        }
    }
    # Check the full spread so no pair of clients can differ by more than 10 cm.
    foreach ($field in 'tracked_z', 'wheeled_z') {
        $values = @($summary.Positions.Values | ForEach-Object { $_[$field] } | Sort-Object)
        if ($values[-1] - $values[0] -gt 0.10d) {
            throw "Clients disagree on $field ($($values[0]) to $($values[-1]) m)"
        }
    }
    $steering = @((Start-SessionClient 'pivot'), (Start-SessionClient 'steer'))
    Wait-SessionStage $steering 15
    foreach ($peer in $steering) { $null = Read-SessionOutput $peer }
}
