#Requires -Version 7.3
param(
    [Parameter(Mandatory)]
    [string] $BuildDirectory,
    [ValidateRange(1, 65535)]
    [int] $Port = 28834,
    [string] $OutputDirectory = (Join-Path $PSScriptRoot '../../temp/phase11/observers')
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'fleet-session.ps1')

$forge = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'tools/forge/map/kinetik-forge-map.exe')).Path
$driverExecutable = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'engine/network/kinetik-tdm-client.exe')).Path
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$stage = [IO.Directory]::CreateDirectory((Join-Path $output "Лимит наблюдателей $([guid]::NewGuid().ToString('N'))")).FullName
$packages = New-TeamMatchPackage $forge $stage

Invoke-NetworkSession $BuildDirectory $packages $stage $Port '' $false -ClientFile 'kinetik-invalid-client.exe' `
    -ServerOptions ($fleet + @('--tdm', '2,2,1')) -Scenario {
        # The transport has 32 slots. Leave two for the configured player seats.
        # Wait for each peer to become ready before opening another connection
        # from loopback so the probe does not hit a burst of pending handshakes.
        $observers = foreach ($number in 1..30) {
            $observer = Start-SessionChild "observer-$number" $client @($endpoint, $clientPackage, 'hold-observer')
            Wait-SessionStage $observer 12 'observer=ready'
            $observer
        }
        $overflow = Start-SessionChild 'overflow-observer' $client @($endpoint, $clientPackage, 'observer-full')
        Wait-SessionStage $overflow 12
        $null = Read-SessionOutput $overflow

        $first = Start-SessionChild 'team-one' $driverExecutable @($clientPackage, $endpoint, '1', 'draw')
        Wait-SessionStage $first 12 'seat=1 waiting=1'
        $second = Start-SessionChild 'team-two' $driverExecutable @($clientPackage, $endpoint, '2', 'draw')
        Wait-SessionStage @($first, $second) 15
        foreach ($driver in $first, $second) {
            if (!(Read-SessionOutput $driver).Contains('score=0:0 ')) { throw "$($driver.Role) did not complete the match" }
        }

        $returning = Start-SessionChild 'returning-player' $client @($endpoint, $clientPackage, 'reconnect-finished')
        Wait-SessionStage $returning 12
        $null = Read-SessionOutput $returning
        $stopped = @($observers | Where-Object { $_.Process.HasExited })
        if ($stopped.Count) { throw "The observer pool did not stay full: $($stopped.Role -join ', ') exited" }
        $summary.Observers = $observers.Count
        $summary.FinalScore = '0:0'
    }

# Reuse the released port and the arena, with a fresh server and result database.
Invoke-NetworkSession $BuildDirectory $packages $stage $Port '' $false -ClientFile 'kinetik-invalid-client.exe' `
    -ServerOptions ($fleet + @('--tdm', '15,2,1')) -Scenario {
        $second = Start-SessionChild 'team-two' $driverExecutable @($clientPackage, $endpoint, '2', 'combat')
        Wait-SessionStage $second 10 'seat=2 waiting=1'
        $first = Start-SessionChild 'rejoining-driver' $client @($endpoint, $clientPackage, 'reconnect-playing')
        Wait-SessionStage @($first, $second) 22
        foreach ($driver in $first, $second) {
            if (!(Read-SessionOutput $driver).Contains('score=2:0 ')) { throw 'Drivers disagree after rejoin' }
        }
        $pending = & $server --pending-result $resultDatabase
        if ($LASTEXITCODE -or !$pending) { throw 'Missing result after rejoin' }
        $record = $pending | ConvertFrom-Json
        if (($record.scores -join ':') -cne '2:0' -or $record.players.Count -ne 2 -or
            $record.players[0].seat -ne 1 -or $record.players[0].kills -ne 2 -or
            $record.players[0].damageDealt -ne 200 -or $record.players[1].deaths -ne 2) {
            throw 'The result did not preserve statistics across the seat transfer'
        }
        $summary.FinalScore = '2:0'
        $summary.MatchId = $record.matchId
    }
