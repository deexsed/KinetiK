#Requires -Version 7.3
param(
    [Parameter(Mandatory)]
    [string] $BuildDirectory,
    [ValidateRange(1, 65532)]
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

$cases = @(
    @{ Mode = 'combat'; Rule = '15,2,1'; Seats = 2; Kills = @(2,0); Cause = 'scoreLimit' }
    @{ Mode = 'draw'; Rule = '2,2,1'; Seats = 2; Kills = @(0,0); Cause = 'timeLimit' }
    @{ Mode = 'full'; Rule = '15,8,10'; Seats = 16; Kills = @(1,0); Cause = 'scoreLimit' }
    @{ Mode = 'moving'; Rule = '7,2,1'; Seats = 2; Kills = @(0,1); Cause = 'timeLimit' }
)
for ($index = 0; $index -lt $cases.Count; ++$index) {
    $case = $cases[$index]
    $mode = $case.Mode
    $seats = $case.Seats
    $expectedScore = ($case.Kills | ForEach-Object { $_ * ($seats / 2) }) -join ':'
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
    $runLogs = Join-Path $stage $mode
    Invoke-NetworkSession $BuildDirectory $sessionPackage $runLogs ($Port + $index) '' $Impaired -ClientFile 'kinetik-tdm-client.exe' `
        -ServerOptions ($assignments + @('--tdm', $case.Rule)) -Scenario {
            $profileArgs = @()
            if ($Impaired) { $profileArgs += 'impaired' }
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
            Wait-SessionStage $drivers 25
            $observer = Start-SessionChild 'late-observer' $client (@($clientPackage, $endpoint, '0', $mode) + $profileArgs)
            Wait-SessionStage $observer 10
            $report = Read-NetworkLog (Join-Path $logs 'server.out')
            $final = [regex]::Matches($report, '(?m)^match_finished_tick=(\d+) scores=(\d+),(\d+) remaining_ticks=(\d+)\s*$')
            if ($final.Count -ne 1) { throw 'Expected exactly one authoritative match result' }
            $fields = $final[0].Groups
            $score = "$($fields[2].Value):$($fields[3].Value)"
            if ($score -cne $expectedScore) { throw "Unexpected server score $score" }
            $generation = if ($mode -eq 'draw') { 0 } else { 1 }
            if ($mode -eq 'full') {
                $events = [regex]::Matches($report, '(?m)^destruction_tick=\d+ generation=(\d+)\s*$')
                if ($events.Count -lt 1 -or $events.Count -gt 8 -or
                    $events[-1].Groups[1].Value -ne [string] $events.Count -or
                    $report -notmatch '\bsnapshot_bytes=1100\b' -or $report -match 'snapshots_over_1100=[1-9]') {
                    throw 'Unexpected destruction generations or full snapshot size'
                }
                $generation = $events.Count
            }
            # Reopen from a separate process twice. A missing acknowledgement must
            # preserve the exact result, even after every player has disconnected.
            $pending = & $server --pending-result $resultDatabase
            if ($LASTEXITCODE -or !$pending) { throw 'Missing persisted result' }
            $retry = & $server --pending-result $resultDatabase
            if ($LASTEXITCODE -or $retry -cne $pending) { throw 'Result changed before acknowledgement' }
            $record = $pending | ConvertFrom-Json
            if (!$report.Contains("match_id=$($record.matchId)") -or
                !$report.Contains("map=$($record.mapId) revision=$($record.revision)") -or
                $record.finishTick -ne [long] $fields[1].Value -or $record.remainingTicks -ne [int] $fields[4].Value -or
                ($record.scores -join ':') -cne $score -or $record.endReason -cne $case.Cause -or
                $record.players.Count -ne $seats) {
                throw 'Persisted result does not match the completed session'
            }
            foreach ($seat in 1..$seats) {
                $player = $record.players[$seat - 1]
                $team = ($seat - 1) % 2
                $kills = $case.Kills[$team]
                if ($player.seat -ne $seat -or $player.team -ne $team -or $player.kills -ne $kills -or
                    $player.deaths -ne $case.Kills[1 - $team] -or $player.damageDealt -ne (100 * $kills)) {
                    throw "Unexpected persisted statistics for seat $seat"
                }
            }
            $summary.Drivers = $seats
            $summary.Generation = $generation
            $summary.MatchId = $record.matchId
            $summary.FinalScore = $score
            $summary.EndReason = $record.endReason
            $summary.RemainingTicks = [int] $fields[4].Value
            $summary.Network = [ordered]@{}
            foreach ($peer in ($drivers + $observer)) {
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
