#Requires -Version 7.3
param(
    [Parameter(Mandatory)]
    [string] $BuildDirectory,
    [Parameter(Mandatory)]
    [string] $PackageDirectory,
    [ValidateRange(1, 65535)]
    [int] $Port = 28820,
    [ValidateRange(2, 16)]
    [int] $Participants = 2,
    [ValidateNotNullOrEmpty()]
    [string] $RemoteServer,
    [switch] $Impaired,
    [switch] $Negative,
    [string] $OutputDirectory = (Join-Path $PSScriptRoot '../../temp/phase8/sessions')
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'child-process.ps1')

Invoke-NetworkSession $BuildDirectory $PackageDirectory $OutputDirectory $Port $RemoteServer $Impaired -ClientFile 'kinetik-session-client.exe' -Scenario {
    $summary.Participants = $Participants
    $summary.Negative = [bool] $Negative
    if ($Negative) {
        $invalid = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'engine/network/kinetik-invalid-client.exe')).Path
        foreach ($mode in 'malformed', 'protocol', 'content', 'unauthorized', 'overload', 'silent') {
            $probe = Start-SessionChild $mode $invalid @($endpoint, $clientPackage, $mode)
            Wait-SessionStage $probe 15
        }
    }
    $observers = @(for ($i = 1; $i -lt $Participants; ++$i) {
        $name = if ($i -eq 1) { 'observer' } else { "observer-$i" }
        Start-SessionClient 'observer' $name
    })
    Wait-SessionStage $observers 12 'role=observer ready=1 generation=0'
    $driver = Start-SessionClient 'driver'
    if ($Negative) {
        Wait-SessionStage $driver 12 'role=driver ready=1 generation=0'
        $occupied = Start-SessionChild 'occupied' $invalid @($endpoint, $clientPackage, 'occupied')
        Wait-SessionStage $occupied 15
        if ($driver.Process.HasExited) { throw 'The original driver left during the occupied-seat probe' }
    }
    Wait-SessionStage ($observers + $driver) 25
    $late = Start-SessionClient 'late'
    Wait-SessionStage $late 25
    $reconnect = Start-SessionClient 'reconnect'
    Wait-SessionStage $reconnect 25
    # Compare the authoritative stop with every view, including the first
    # snapshot received by the returning driver before reverse input.
    foreach ($peer in (@($driver) + $observers + @($late, $reconnect))) {
        $output = Read-SessionOutput $peer
        $field = if ($peer.Role -eq 'reconnect') { 'x' } else { 'stopped_x' }
        $reported = Get-SessionCoordinate $output $field $peer.Role
        if ($peer.Role -eq 'driver') {
            $position = $reported
        } elseif ($reported -ne $position) {
            throw "Driver stopped at $position but $($peer.Role) reported $($reported)"
        }
    }
}
