#Requires -Version 7.3
param(
    [Parameter(Mandatory)]
    [string] $BuildDirectory,
    [ValidateRange(1, 65531)]
    [int] $Port = 28832,
    [switch] $Impaired,
    [string] $OutputDirectory = (Join-Path $PSScriptRoot '../../temp/phase11/tdm')
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'fleet-session.ps1')

$forge = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'tools/forge/map/kinetik-forge-map.exe')).Path
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$stage = Join-Path $output "Карта командного боя $([guid]::NewGuid().ToString('N'))"
$null = [IO.Directory]::CreateDirectory($stage)
$packages = New-TeamMatchPackage $forge $stage

. (Join-Path $PSScriptRoot 'tdm-results.ps1')
for ($index = 0; $index -lt $tdmCases.Count; ++$index) {
    $case = $tdmCases[$index]
    $mode = $case.Mode
    $seats = $case.Seats
    $assignments = $fleet
    $sessionPackage = $packages
    if ($mode -eq 'moving') {
        $arena = [IO.Directory]::CreateDirectory((Join-Path $stage 'Встречное движение')).FullName
        $sessionPackage = New-TeamMatchPackage $forge $arena -Moving
    } elseif ($mode -eq 'full') {
        $arena = [IO.Directory]::CreateDirectory((Join-Path $stage 'Полный состав')).FullName
        $sessionPackage = New-TeamMatchPackage $forge $arena -FullRoster
        $assignments = foreach ($seat in 1..$seats) {
            if ($seat % 2) { '--tracked' } else { '--wheeled' }
            '9d7417d0-9ce3-4793-83be-{0:d12}' -f $seat
        }
    }
    $options = $assignments + @('--tdm', $case.Rule)
    if ($case.ContainsKey('Shield')) { $options += @('--respawn-shield', $case.Shield) }
    $runLogs = Join-Path $stage $mode
    Invoke-NetworkSession $BuildDirectory $sessionPackage $runLogs ($Port + $index) '' $Impaired -ClientFile 'kinetik-tdm-client.exe' `
        -ServerOptions $options -Scenario {
            $profileArgs = @()
            if ($Impaired) { $profileArgs += 'impaired' }
            # Start before the drivers to observe the whole match without occupying a seat.
            $watcher = Start-SessionChild 'live-observer' $client (@($clientPackage, $endpoint, 'watch', $mode) + $profileArgs)
            Wait-SessionStage $watcher 10 'seat=0 waiting=1'
            # Bound concurrent loopback handshakes, but avoid paying the simulated
            # RTT serially for every driver. Admit the last driver only after all
            # other seats have observed the waiting phase.
            $drivers = @()
            for ($first = 1; $first -lt $seats; $first += 3) {
                $last = [Math]::Min($first + 2, $seats - 1)
                $batch = foreach ($seat in $first..$last) {
                    Start-SessionChild "seat-$seat" $client (@($clientPackage, $endpoint, [string] $seat, $mode) + $profileArgs)
                }
                Wait-SessionStage $batch 10 ' waiting=1'
                $drivers += $batch
            }
            $drivers += Start-SessionChild "seat-$seats" $client (@($clientPackage, $endpoint, [string] $seats, $mode) + $profileArgs)
            Wait-SessionStage ($drivers + $watcher) 25
            $observer = Start-SessionChild 'late-observer' $client (@($clientPackage, $endpoint, '0', $mode) + $profileArgs)
            Wait-SessionStage $observer 10
            $report = Read-NetworkLog (Join-Path $logs 'server.out')
            # Reopen from a separate process twice. A missing acknowledgement must
            # preserve the exact result, even after every player has disconnected.
            $pending = & $server --pending-result $resultDatabase
            if ($LASTEXITCODE -or !$pending) { throw 'Missing persisted result' }
            $retry = & $server --pending-result $resultDatabase
            if ($LASTEXITCODE -or $retry -cne $pending) { throw 'Result changed before acknowledgement' }
            $record = $pending | ConvertFrom-Json
            $generation = Assert-TdmResult $case $report $record
            $score = $record.scores -join ':'
            $summary.Drivers = $seats
            $summary.Generation = $generation
            $summary.MatchId = $record.matchId
            $summary.FinalScore = $score
            $summary.EndReason = $record.endReason
            $summary.RemainingTicks = $record.remainingTicks
            $summary.Network = [ordered]@{}
            foreach ($peer in ($drivers + $watcher + $observer)) {
                $result = Read-SessionOutput $peer
                if ($result -cnotmatch '(?m)^network .*ping_ms=(-?\d+) pending=\d+ discarded=(\d+) corrections=(\d+) correction_p95_m=([0-9.]+) ') {
                    throw "Missing network diagnostics for $($peer.Role)"
                }
                $summary.Network[$peer.Role] = @{
                    PingMs = [int] $Matches[1]
                    DiscardedSnapshots = [int] $Matches[2]
                    Corrections = [int] $Matches[3]
                    CorrectionP95Metres = [double]::Parse($Matches[4], [Globalization.CultureInfo]::InvariantCulture)
                }
                if (!$result.Contains("score=$score ") -or
                    !$result.Contains("remaining_ticks=$($summary.RemainingTicks) generation=$generation ")) {
                    throw "$($peer.Role) disagrees with the server result or destruction state"
                }
            }
        }
}
