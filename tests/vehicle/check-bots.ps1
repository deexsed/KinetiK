#Requires -Version 7.3
param(
    [Parameter(Mandatory)]
    [string] $BuildDirectory,
    [ValidateRange(1, 65535)]
    [int] $Port = 28945,
    [switch] $SolidBarrier,
    [switch] $Teams,
    [string] $OutputDirectory = (Join-Path $PSScriptRoot '../../temp/phase12/bots')
)

$ErrorActionPreference = 'Stop'
if ($Teams -and $SolidBarrier) { throw 'The solid barrier belongs to the two-bot arena' }
. (Join-Path $PSScriptRoot 'fleet-session.ps1')
. (Join-Path $PSScriptRoot 'tdm-bots.ps1')

$forge = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'tools/forge/map/kinetik-forge-map.exe')).Path
$invalid = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'engine/network/kinetik-invalid-client.exe')).Path
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$stage = [IO.Directory]::CreateDirectory((Join-Path $output "Матч ботов $([guid]::NewGuid().ToString('N'))")).FullName
if ($Teams) {
    $packages = New-TeamMatchPackage $forge $stage -BotTeams
    $roster = $teamFleet
    $mode = 'teams'
    $limit = 5
} else {
    $packages = New-TeamMatchPackage $forge $stage -Moving -SpawnWalls -SolidBarrier:$SolidBarrier
    $roster = $fleet
    $mode = 'bots'
    $limit = 3
}
$seats = $roster.Count / 2
$expectedGeneration = [int] (!$SolidBarrier -and !$Teams)

Invoke-NetworkSession $BuildDirectory $packages $stage $Port '' $false -ClientFile 'kinetik-tdm-client.exe' `
    -ServerOptions ($roster + @('--tdm', "30,$limit,1")) -Scenario {
        $watcher = Start-SessionChild 'live-observer' $client @($clientPackage, $endpoint, 'watch', $mode)
        Wait-SessionStage $watcher 10 "$mode=waiting"
        $bots = @(Start-TdmBots -ExpectedSeats $seats)
        Wait-SessionStage $watcher 10 "$mode=playing"
        $driver = Start-SessionChild 'rejected-driver' $invalid @($endpoint, $clientPackage, 'occupied-vehicle')
        Wait-SessionStage $driver 10
        Wait-SessionStage ($bots + $watcher) 42
        $observer = Start-SessionChild 'late-observer' $client @($clientPackage, $endpoint, '0', $mode)
        Wait-SessionStage $observer 12

        $pending = & $server --pending-result $resultDatabase
        if ($LASTEXITCODE -or !$pending) { throw 'Missing persisted bot team result' }
        $record = $pending | ConvertFrom-Json
        $score = $record.scores -join ':'
        $winner = if ($record.scores[0] -eq $limit) { 0 } else { 1 }
        if ($record.scores.Count -ne 2 -or $record.scores[$winner] -ne $limit -or
            $record.scores[1 - $winner] -lt 0 -or $record.scores[1 - $winner] -ge $limit -or $record.schemaVersion -ne 1 -or
            $record.mode -cne 'tdm' -or $record.endReason -cne 'scoreLimit' -or
            !$record.PSObject.Properties['winner'] -or $null -eq $record.winner -or $record.winner -ne $winner -or
            $record.remainingTicks -le 0 -or $record.remainingTicks -gt 1800 -or $record.players.Count -ne $seats -or
            $record.config.durationTicks -ne 1800 -or $record.config.scoreLimit -ne $limit -or
            $record.config.respawnDelayTicks -ne 60) {
            throw 'Persisted bot team match has an unexpected result or configuration'
        }

        $report = Read-NetworkLog (Join-Path $logs 'server.out')
        $starts = [regex]::Matches($report, '(?m)^match_started_tick=(\d+)\r?$')
        $final = [regex]::Matches($report, '(?m)^match_finished_tick=(\d+) scores=(\d+),(\d+) remaining_ticks=(\d+)\r?$')
        if ($starts.Count -ne 1 -or $final.Count -ne 1 -or
            !$report.Contains("match_id=$($record.matchId)") -or
            !$report.Contains("map=$($record.mapId) revision=$($record.revision)") -or
            $record.finishTick -ne [long] $final[0].Groups[1].Value -or
            $score -cne "$($final[0].Groups[2].Value):$($final[0].Groups[3].Value)" -or
            $record.remainingTicks -ne [int] $final[0].Groups[4].Value -or
            $record.finishTick - [long] $starts[0].Groups[1].Value + $record.remainingTicks -ne 1801) {
            throw 'Persisted bot team match disagrees with the authoritative result'
        }

        $kills = @(0, 0)
        $deaths = @(0, 0)
        $damageDealt = @(0, 0)
        $damageTaken = @(0, 0)
        foreach ($seat in 1..$seats) {
            $bot = $record.players[$seat - 1]
            $team = ($seat - 1) % 2
            $down = $bot.health -eq 0
            if ($bot.seat -ne $seat -or $bot.team -ne $team -or $bot.health -notin (0, 50, 100) -or
                $bot.deaths -ne $bot.life + [int] $down -or
                ($down -and ($bot.respawnTicks -lt 1 -or $bot.respawnTicks -gt 60)) -or
                (!$down -and $bot.respawnTicks -ne 0)) {
                throw "Unexpected persisted state for bot in seat $seat"
            }
            if (!$Teams -and $team -ne $winner -and (!$down -or $bot.life -ne $limit - 1)) {
                throw 'The last elimination did not finish the duel'
            }
            $kills[$team] += $bot.kills
            $deaths[$team] += $bot.deaths
            $damageDealt[$team] += $bot.damageDealt
            $damageTaken[$team] += 100 * $bot.life + (100 - $bot.health)
        }
        foreach ($team in 0..1) {
            $opponent = 1 - $team
            if ($kills[$team] -ne $record.scores[$team] -or $deaths[$team] -ne $record.scores[$opponent] -or
                $damageDealt[$team] -ne $damageTaken[$opponent]) {
                throw "Persisted team $team has inconsistent kills, deaths or damage totals"
            }
        }
        foreach ($driver in $bots) {
            $seat = $driver.Role.Substring('bot-'.Length)
            $result = Read-SessionOutput $driver
            if ($result -cnotmatch "(?m)^seat=$seat score=${score} generation=$expectedGeneration actions=[1-9][0-9]* result=passed\r?$") {
                throw "$($driver.Role) reported no actions or disagreed with the persisted result"
            }
        }
        foreach ($peer in $watcher, $observer) {
            $result = Read-SessionOutput $peer
            if ($result -cnotmatch "(?m)^seat=0 score=${score} .*remaining_ticks=$($record.remainingTicks) generation=$expectedGeneration ") {
                throw "$($peer.Role) disagrees with the final score, clock or destruction state"
            }
            foreach ($bot in $record.players) {
                if ($result -cnotmatch "(?m)^bot=$($bot.seat) health=$($bot.health) life=$($bot.life) respawn_ticks=$($bot.respawnTicks)\r?$") {
                    throw "$($peer.Role) disagrees with the final state of bot in seat $($bot.seat)"
                }
            }
        }
        $summary.SolidBarrier = $SolidBarrier.IsPresent
        $summary.MatchId = $record.matchId
        $summary.FinalScore = $score
        $summary.EndReason = $record.endReason
        $summary.RemainingTicks = $record.remainingTicks
        $summary.Players = $record.players
    }
