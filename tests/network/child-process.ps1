# Shared by the UDP prototype and runtime session tests. Only process objects
# returned by Start-NetworkChild belong to the current test.
function Start-NetworkChild([string] $ExecutablePath, [string[]] $Arguments, [string] $Role, [string] $LogDirectory) {
    $start = [Diagnostics.ProcessStartInfo]::new($ExecutablePath)
    foreach ($argument in $Arguments) {
        $start.ArgumentList.Add($argument)
    }
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $child = @{ Role = $Role; Process = $null; Out = $null; Err = $null; CopyOut = $null; CopyErr = $null }
    try {
        foreach ($stream in 'out', 'err') {
            $child[$stream] = [IO.FileStream]::new((Join-Path $LogDirectory "$Role.$stream"),
                [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read, 1)
        }
        $child.Process = [Diagnostics.Process]::Start($start)
        $child.CopyOut = $child.Process.StandardOutput.BaseStream.CopyToAsync($child.Out)
        $child.CopyErr = $child.Process.StandardError.BaseStream.CopyToAsync($child.Err)
        return $child
    } catch {
        Close-NetworkChild $child
        throw
    }
}

function Read-NetworkLog([string] $LogPath) {
    $stream = [IO.FileStream]::new($LogPath, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try {
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8)
        try {
            return $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }
    } finally {
        $stream.Dispose()
    }
}

function Close-NetworkChild($Child) {
    try {
        if ($Child.Process -and -not $Child.Process.HasExited) {
            $Child.Process.Kill()
            if (-not $Child.Process.WaitForExit(5000)) {
                throw "Timed out stopping $($Child.Role)"
            }
        }
        foreach ($copy in $Child.CopyOut, $Child.CopyErr) {
            if ($copy -and -not $copy.Wait(5000)) {
                throw "Timed out draining logs for $($Child.Role)"
            }
        }
    } finally {
        if ($Child.Out) { $Child.Out.Dispose() }
        if ($Child.Err) { $Child.Err.Dispose() }
        if ($Child.Process) { $Child.Process.Dispose() }
    }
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

function Read-SessionOutput($Peer) {
    if (-not $Peer.CopyOut.Wait(5000)) { throw "Timed out reading $($Peer.Role) output" }
    $output = Read-NetworkLog (Join-Path $logs "$($Peer.Role).out")
    if ($output -notmatch '(?:^|\s)result=passed(?:\s|$)') { throw "Missing success marker for $($Peer.Role)" }
    return $output
}

function Get-SessionCoordinate([string] $Output, [string] $Field, [string] $Role) {
    $pattern = '(?:^|\s)' + [regex]::Escape($Field) + '=(-?[0-9]+(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?)(?:\s|$)'
    if ($Output -cnotmatch $pattern) {
        throw "Missing $Field coordinate for $Role"
    }
    return [decimal]::Parse($Matches[1], [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture)
}

# The scenario runs inside this scope so all child handles and logs have a single
# lifetime, including when setup, admission or an assertion fails.
function Invoke-NetworkSession(
    [string] $BuildDirectory, [string] $PackageDirectory, [string] $OutputDirectory,
    [int] $Port, [string] $RemoteServer, [bool] $Impaired, [string] $ClientFile,
    [scriptblock] $Scenario, [string[]] $ServerOptions = @(), [switch] $ServerArchive
) {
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

    $client = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory "engine/network/$ClientFile")).Path
    $clientPackage = (Resolve-Path -LiteralPath (Join-Path $PackageDirectory 'windows-client')).Path
    $manifest = Join-Path $clientPackage 'manifest.kmap'

    if (-not $RemoteServer) {
        $server = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'apps/server/kinetik-game-server.exe')).Path
        $serverName = if ($ServerArchive) { 'linux-server.kpak' } else { 'linux-server' }
        $serverPackage = (Resolve-Path -LiteralPath (Join-Path $PackageDirectory $serverName)).Path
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
        ManifestSha256 = (Get-FileHash -LiteralPath $manifest -Algorithm SHA256).Hash
        ClientSha256 = (Get-FileHash -LiteralPath $client -Algorithm SHA256).Hash
        Passed = $false
    }

    Write-Host "Session logs in $logs"
    try {
        if (-not $RemoteServer) {
            if ($ServerOptions -contains '--tdm') {
                $resultDatabase = Join-Path $logs 'Итоги матчей.sqlite'
                $ServerOptions += @('--result-db', $resultDatabase)
            }
            $localServer = Start-SessionChild 'server' $server (@('--map', $serverPackage, '--listen-test', $endpoint) + $ServerOptions)
            Wait-SessionStage $localServer 10 "listening_udp=$endpoint test_session=1"
        }
        & $Scenario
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
}
