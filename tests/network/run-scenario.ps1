#Requires -Version 7.3
param(
    [Parameter(Mandatory)]
    [string] $Executable,
    [Parameter(Mandatory)]
    [string] $Collision,
    [ValidateSet('clean', 'lossy')]
    [string] $Profile = 'clean',
    [ValidateRange(1024, 65535)]
    [int] $Port = 27020,
    [ValidateRange(1, 2147483000)]
    [int] $Seed = 9102,
    [string] $RemoteServer,
    [string] $OutputDirectory = 'build/network-runs'
)

$ErrorActionPreference = 'Stop'
$executablePath = (Resolve-Path -LiteralPath $Executable).Path
$collisionPath = (Resolve-Path -LiteralPath $Collision).Path
$serverEndpoint = if ($RemoteServer) {
    [Net.IPEndPoint]::Parse($RemoteServer)
} else {
    [Net.IPEndPoint]::new([Net.IPAddress]::Loopback, $Port)
}
if ($serverEndpoint.AddressFamily -ne [Net.Sockets.AddressFamily]::InterNetwork -or
    $serverEndpoint.Port -eq 0 -or $serverEndpoint.Address.Equals([Net.IPAddress]::Any)) {
    throw 'Use a numeric IPv4 endpoint with a nonzero UDP port.'
}
$runName = "$Profile-$($serverEndpoint.Port)-$Seed-$([DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds())-$PID"
$logRoot = New-Item -ItemType Directory -Path (Join-Path $OutputDirectory $runName) -Force
$children = [Collections.Generic.List[object]]::new()
$relays = [Collections.Generic.List[object]]::new()
$clock = [Diagnostics.Stopwatch]::StartNew()
$delayMs = 50
$dropProbability = 0.01

function Start-Peer([string] $Role, [Net.IPEndPoint] $Endpoint) {
    $start = [Diagnostics.ProcessStartInfo]::new($executablePath)
    foreach ($argument in $Role, $collisionPath, $Endpoint.ToString()) {
        $start.ArgumentList.Add($argument)
    }
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $outFile = [IO.FileStream]::new((Join-Path $logRoot.FullName "$Role.out"), [IO.FileMode]::CreateNew,
        [IO.FileAccess]::Write, [IO.FileShare]::Read, 1)
    $errFile = $null
    $process = $null
    try {
        $errFile = [IO.FileStream]::new((Join-Path $logRoot.FullName "$Role.err"), [IO.FileMode]::CreateNew,
            [IO.FileAccess]::Write, [IO.FileShare]::Read, 1)
        $process = [Diagnostics.Process]::Start($start)
        $children.Add(@{
            Role = $Role
            Process = $process
            Out = $outFile
            Err = $errFile
            CopyOut = $process.StandardOutput.BaseStream.CopyToAsync($outFile)
            CopyErr = $process.StandardError.BaseStream.CopyToAsync($errFile)
        })
    } catch {
        if ($process -and -not $process.HasExited) {
            $process.Kill()
            $process.WaitForExit()
        }
        if ($process) { $process.Dispose() }
        if ($errFile) { $errFile.Dispose() }
        $outFile.Dispose()
        throw
    }
}

function New-UdpSocket {
    [Net.Sockets.Socket]::new([Net.Sockets.AddressFamily]::InterNetwork,
        [Net.Sockets.SocketType]::Dgram, [Net.Sockets.ProtocolType]::Udp)
}

function New-Relay([string] $Role, [int] $Stream) {
    $clientSide = New-UdpSocket
    $serverSide = $null
    try {
        $clientSide.Bind([Net.IPEndPoint]::new([Net.IPAddress]::Loopback, 0))
        $serverSide = New-UdpSocket
        $serverSide.Connect($serverEndpoint)
        $relay = @{
            Role = $Role
            ClientSocket = $clientSide
            ServerSocket = $serverSide
            ClientEndpoint = $null
            ClientRng = [Random]::new($Seed + $Stream)
            ServerRng = [Random]::new($Seed + $Stream + 1)
            ClientReceived = 0
            ClientDropped = 0
            ClientPortUnreachable = 0
            ServerReceived = 0
            ServerDropped = 0
            Pending = [Collections.Generic.Queue[object]]::new()
            Buffer = [byte[]]::new(65536)
        }
        $relays.Add($relay)
        $relay
    } catch {
        if ($serverSide) { $serverSide.Dispose() }
        $clientSide.Dispose()
        throw
    }
}

function Receive-Packets($Relay, [bool] $ClientToServer) {
    $socket = if ($ClientToServer) { $Relay.ClientSocket } else { $Relay.ServerSocket }
    $rng = if ($ClientToServer) { $Relay.ClientRng } else { $Relay.ServerRng }
    for ($packet = 0; $packet -lt 64 -and $socket.Poll(0, [Net.Sockets.SelectMode]::SelectRead); ++$packet) {
        if ($ClientToServer) {
            [Net.EndPoint] $source = [Net.IPEndPoint]::new([Net.IPAddress]::Any, 0)
            try {
                $length = $socket.ReceiveFrom($Relay.Buffer, [ref] $source)
            } catch [Net.Sockets.SocketException] {
                # Winsock reports an ICMP Port Unreachable from an earlier UDP send here.
                if (!$IsWindows -or $_.Exception.GetBaseException().SocketErrorCode -ne [Net.Sockets.SocketError]::ConnectionReset) {
                    throw
                }
                ++$Relay.ClientPortUnreachable
                continue
            }
            $Relay.ClientEndpoint = $source
            ++$Relay.ClientReceived
        } else {
            $length = $socket.Receive($Relay.Buffer)
            if (-not $Relay.ClientEndpoint) { continue }
            ++$Relay.ServerReceived
        }
        if ($rng.NextDouble() -lt $dropProbability) {
            if ($ClientToServer) { ++$Relay.ClientDropped } else { ++$Relay.ServerDropped }
            continue
        }
        if ($Relay.Pending.Count -ge 4096) {
            throw "UDP delay queue overflow for $($Relay.Role)"
        }
        $body = [byte[]]::new($length)
        [Buffer]::BlockCopy($Relay.Buffer, 0, $body, 0, $length)
        $Relay.Pending.Enqueue(@{
            SendAt = $clock.Elapsed.TotalMilliseconds + $delayMs
            ClientToServer = $ClientToServer
            ClientEndpoint = $Relay.ClientEndpoint
            Body = $body
        })
    }
}

function Test-ServerReady([string] $LogPath) {
    $stream = [IO.FileStream]::new($LogPath, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try {
        $reader = [IO.StreamReader]::new($stream)
        try {
            $reader.ReadToEnd().Contains('listening_udp=')
        } finally {
            $reader.Dispose()
        }
    } finally {
        $stream.Dispose()
    }
}

try {
    if (-not $RemoteServer) {
        Start-Peer 'server' $serverEndpoint
        $startupDeadline = $clock.Elapsed + [TimeSpan]::FromSeconds(6)
        $serverLog = Join-Path $logRoot.FullName 'server.out'
        while (-not (Test-ServerReady $serverLog)) {
            if ($children[0].Process.HasExited -or $clock.Elapsed -ge $startupDeadline) {
                throw "Server failed to start. Logs in $($logRoot.FullName)"
            }
            Start-Sleep -Milliseconds 25
        }
    }
    foreach ($role in 'driver', 'observer') {
        $destination = $serverEndpoint
        if ($Profile -eq 'lossy') {
            $relay = New-Relay $role ($relays.Count * 2)
            $destination = $relay.ClientSocket.LocalEndPoint
        }
        Start-Peer $role $destination
    }

    while ($children.Where({ -not $_.Process.HasExited }).Count -gt 0) {
        if ($children.Where({ $_.Process.HasExited -and $_.Process.ExitCode -ne 0 }).Count -gt 0 -or
            $clock.Elapsed.TotalSeconds -gt 55) {
            throw "Scenario failed. Logs in $($logRoot.FullName)"
        }
        foreach ($relay in $relays) {
            Receive-Packets $relay $true
            Receive-Packets $relay $false
            while ($relay.Pending.Count -gt 0 -and $relay.Pending.Peek().SendAt -le $clock.Elapsed.TotalMilliseconds) {
                $packet = $relay.Pending.Dequeue()
                if ($packet.ClientToServer) {
                    [void] $relay.ServerSocket.Send($packet.Body)
                } else {
                    [void] $relay.ClientSocket.SendTo($packet.Body, $packet.ClientEndpoint)
                }
            }
        }
        Start-Sleep -Milliseconds 1
    }
    if ($children.Where({ $_.Process.ExitCode -ne 0 }).Count -gt 0) {
        throw "Scenario failed. Logs in $($logRoot.FullName)"
    }
} finally {
    foreach ($child in $children) {
        if (-not $child.Process.HasExited) {
            $child.Process.Kill()
            $child.Process.WaitForExit()
        }
        [void] $child.CopyOut.GetAwaiter().GetResult()
        [void] $child.CopyErr.GetAwaiter().GetResult()
        $child.Out.Dispose()
        $child.Err.Dispose()
        $child.Process.Dispose()
    }
    foreach ($relay in $relays) {
        $relay.ClientSocket.Dispose()
        $relay.ServerSocket.Dispose()
    }
    $summary = @{
        Profile = $Profile
        UdpServer = $serverEndpoint.ToString()
        RelaySeed = if ($Profile -eq 'lossy') { $Seed } else { $null }
        OneWayDelayMilliseconds = if ($Profile -eq 'lossy') { $delayMs } else { 0 }
        DropProbabilityPerDirection = if ($Profile -eq 'lossy') { $dropProbability } else { 0 }
        Runtime = [Environment]::Version.ToString()
        OS = [Runtime.InteropServices.RuntimeInformation]::OSDescription
        ExecutableSha256 = (Get-FileHash -LiteralPath $executablePath -Algorithm SHA256).Hash
        CollisionSha256 = (Get-FileHash -LiteralPath $collisionPath -Algorithm SHA256).Hash
        Routes = @($relays | ForEach-Object { @{
            Role = $_.Role
            ClientToServerPackets = $_.ClientReceived
            ClientToServerDropped = $_.ClientDropped
            ClientPortUnreachable = $_.ClientPortUnreachable
            ServerToClientPackets = $_.ServerReceived
            ServerToClientDropped = $_.ServerDropped
        } })
    }
    $summary | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $logRoot.FullName 'profile.json')
    Write-Host "Logs: $($logRoot.FullName)"
}
