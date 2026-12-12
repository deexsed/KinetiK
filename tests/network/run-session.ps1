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

$endpoint = if ($RemoteServer) {
    $address = [Net.IPEndPoint]::Parse($RemoteServer)
    if ($address.AddressFamily -ne [Net.Sockets.AddressFamily]::InterNetwork -or
        $address.ToString() -cne $RemoteServer -or $address.Port -eq 0 -or
        $address.Address.GetAddressBytes()[0] -notin (1..223)) {
        throw 'Expected a unicast IPv4 address and a nonzero UDP port.'
    }
    $address.ToString()
} else {
    "127.0.0.1:$Port"
}

$client = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'engine/network/kinetik-session-client.exe')).Path
$clientPackage = (Resolve-Path -LiteralPath (Join-Path $PackageDirectory 'windows-client')).Path
$manifest = Join-Path $clientPackage 'manifest.kmap'
if ($Negative) {
    $invalid = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'engine/network/kinetik-invalid-client.exe')).Path
}
if (-not $RemoteServer) {
    $server = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'apps/server/kinetik-game-server.exe')).Path
    $serverPackage = (Resolve-Path -LiteralPath (Join-Path $PackageDirectory 'linux-server')).Path
}

$profileName = if ($Impaired) { 'impaired' } else { 'clean' }
$runName = "$profileName-$([DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds())-$PID"
$logPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$logs = [IO.Directory]::CreateDirectory((Join-Path $logPath $runName)).FullName
$children = [Collections.Generic.List[object]]::new()
$localServer = $null
$summary = [ordered]@{
    Endpoint = $endpoint
    Remote = [bool] $RemoteServer
    Profile = $profileName
    Participants = $Participants
    Negative = [bool] $Negative
    ManifestSha256 = (Get-FileHash -LiteralPath $manifest -Algorithm SHA256).Hash
    ClientSha256 = (Get-FileHash -LiteralPath $client -Algorithm SHA256).Hash
    Passed = $false
}

function Start-SessionChild([string] $Role, [string] $Executable, [string[]] $Arguments) {
    $child = Start-NetworkChild $Executable $Arguments $Role $logs
    $children.Add($child)
    return $child
}

function Start-SessionClient([string] $Role, [string] $LogName = $Role) {
    $arguments = @($clientPackage, $endpoint, $Role)
    if ($Impaired) { $arguments += 'impaired' }
    return Start-SessionChild $LogName $client $arguments
}

function Wait-SessionStage([object[]] $Peers, [int] $TimeoutSeconds, [string] $ReadyMarker) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    while ($clock.Elapsed.TotalSeconds -lt $TimeoutSeconds) {
        if ($localServer -and $localServer.Process.HasExited) {
            throw "Local server exited with code $($localServer.Process.ExitCode)"
        }
        $finished = $true
        foreach ($peer in $Peers) {
            $role = $peer.Role
            if ($peer.Process.HasExited) {
                if ($ReadyMarker -or $peer.Process.ExitCode -ne 0) {
                    throw "$role exited during the session with code $($peer.Process.ExitCode)"
                }
            } elseif (-not $ReadyMarker -or -not (Read-NetworkLog (Join-Path $logs "$role.out")).Contains($ReadyMarker)) {
                $finished = $false
            }
        }
        if ($finished) { return }
        Start-Sleep -Milliseconds 25
    }
    throw "Timed out after $TimeoutSeconds seconds waiting for $($Peers.Role -join ', ')"
}

Write-Host "Session logs in $logs"
try {
    if (-not $RemoteServer) {
        $localServer = Start-SessionChild 'server' $server @('--map', $serverPackage, '--listen-test', $endpoint)
        Wait-SessionStage $localServer 10 "listening_udp=$endpoint test_session=1"
    }
    if ($Negative) {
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
        if (-not $peer.CopyOut.Wait(5000)) { throw "Timed out reading $($peer.Role) position" }
        $output = Read-NetworkLog (Join-Path $logs "$($peer.Role).out")
        $field = if ($peer.Role -eq 'reconnect') { ' x=' } else { ' stopped_x=' }
        if ($output -notmatch "$field(-?[0-9]+(?:\.[0-9]+)?)(?:\s|$)") {
            throw "Missing authoritative position for $($peer.Role)"
        }
        if ($peer.Role -eq 'driver') {
            $position = $Matches[1]
        } elseif ($Matches[1] -cne $position) {
            throw "Driver stopped at $position but $($peer.Role) reported $($Matches[1])"
        }
    }
    $summary.Passed = $true
} finally {
    $cleanupErrors = [Collections.Generic.List[string]]::new()
    foreach ($child in $children) {
        try {
            Close-NetworkChild $child
        } catch {
            $cleanupErrors.Add($_.Exception.Message)
        }
    }
    if ($cleanupErrors.Count) { $summary.Passed = $false }
    $summary | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $logs 'summary.json') -Encoding utf8NoBOM
    if ($cleanupErrors.Count) { throw ($cleanupErrors -join ', ') }
}

foreach ($child in $children) {
    if ($child.Role -ne 'server') {
        Write-Host (Read-NetworkLog (Join-Path $logs "$($child.Role).out")).Trim()
    }
}
Write-Host "Session passed on $endpoint ($profileName)"
