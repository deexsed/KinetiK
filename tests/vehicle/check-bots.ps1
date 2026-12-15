#Requires -Version 7.3
param(
    [Parameter(Mandatory)]
    [string] $BuildDirectory,
    [ValidateRange(1, 65535)]
    [int] $Port = 28945,
    [switch] $SolidBarrier,
    [string] $OutputDirectory = (Join-Path $PSScriptRoot '../../temp/phase12/bots')
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'fleet-session.ps1')
. (Join-Path $PSScriptRoot 'tdm-bots.ps1')

$forge = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'tools/forge/map/kinetik-forge-map.exe')).Path
$invalid = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'engine/network/kinetik-invalid-client.exe')).Path
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$stage = [IO.Directory]::CreateDirectory((Join-Path $output "Матч ботов $([guid]::NewGuid().ToString('N'))")).FullName
$packages = New-TeamMatchPackage $forge $stage -Moving -SpawnWalls -SolidBarrier:$SolidBarrier
$expectedGeneration = [int] (!$SolidBarrier)

Invoke-NetworkSession $BuildDirectory $packages $stage $Port '' $false -ClientFile 'kinetik-tdm-client.exe' `
    -ServerOptions ($fleet + @('--tdm', '30,3,1')) -Scenario {
        $watcher = Start-SessionChild 'live-observer' $client @($clientPackage, $endpoint, 'watch', 'bots')
        Wait-SessionStage $watcher 10 'bots=waiting'
        $bots = @(Start-TdmBots)
        Wait-SessionStage $watcher 10 'bots=playing'
        $driver = Start-SessionChild 'rejected-driver' $invalid @($endpoint, $clientPackage, 'occupied-vehicle')
        Wait-SessionStage $driver 10
        Wait-SessionStage ($bots + $watcher) 42
        $observer = Start-SessionChild 'late-observer' $client @($clientPackage, $endpoint, '0', 'bots')
        Wait-SessionStage $observer 12

        $pending = & $server --pending-result $resultDatabase
        if ($LASTEXITCODE -or !$pending) { throw 'Missing persisted bot result' }
        $record = $pending | ConvertFrom-Json
        $score = $record.scores -join ':'
        $winner = if ($record.scores[0] -eq 3) { 0 } else { 1 }
        if ($score -cnotmatch '^(3:[0-2]|[0-2]:3)$' -or $record.schemaVersion -ne 1 -or
            $record.mode -cne 'tdm' -or $record.endReason -cne 'scoreLimit' -or
            $record.winner -ne $winner -or $record.remainingTicks -le 0 -or $record.players.Count -ne 2 -or
            $record.config.durationTicks -ne 1800 -or $record.config.scoreLimit -ne 3 -or
            $record.config.respawnDelayTicks -ne 60) {
            throw 'Persisted bot match has an unexpected result or configuration'
        }
        $report = Read-NetworkLog (Join-Path $logs 'server.out')
        $starts = [regex]::Matches($report, '(?m)^match_started_tick=(\d+)\s*$')
        $final = [regex]::Matches($report, '(?m)^match_finished_tick=(\d+) scores=(\d+),(\d+) remaining_ticks=(\d+)\s*$')
        if ($starts.Count -ne 1 -or $final.Count -ne 1 -or
            !$report.Contains("match_id=$($record.matchId)") -or
            $record.finishTick -ne [long] $final[0].Groups[1].Value -or
            $score -cne "$($final[0].Groups[2].Value):$($final[0].Groups[3].Value)" -or
            $record.remainingTicks -ne [int] $final[0].Groups[4].Value -or
            $record.finishTick - [long] $starts[0].Groups[1].Value + $record.remainingTicks -ne 1801) {
            throw 'Persisted bot match disagrees with the server clock or final score'
        }
        for ($i = 0; $i -lt 2; ++$i) {
            $seat = $i + 1
            $bot = $record.players[$i]
            $target = $record.players[1 - $i]
            $damage = 100 * $record.scores[$i]
            if ($target.health -gt 0) { $damage += 100 - $target.health }
            if ($bot.seat -ne $seat -or $bot.team -ne $i -or $bot.kills -ne $record.scores[$i] -or
                $bot.deaths -ne $record.scores[1 - $i] -or $bot.damageDealt -ne $damage -or
                ($i -ne $winner -and ($bot.health -ne 0 -or $bot.life -ne 2 -or $bot.respawnTicks -le 0))) {
                throw "Unexpected persisted statistics for bot in seat $seat"
            }
        }
        foreach ($driver in $bots) {
            $result = Read-SessionOutput $driver
            if (!$result.Contains("score=$score ") -or $result -notmatch 'actions=[1-9][0-9]* ') {
                throw "$($driver.Role) reported no actions or a different score"
            }
        }
        foreach ($peer in $watcher, $observer) {
            $result = Read-SessionOutput $peer
            if (!$result.Contains("score=$score ") -or
                !$result.Contains("remaining_ticks=$($record.remainingTicks) generation=$expectedGeneration ")) {
                throw "$($peer.Role) disagrees with the final bot match score, clock or destruction state"
            }
            foreach ($bot in $record.players) {
                if (!$result.Contains("bot=$($bot.seat) health=$($bot.health) life=$($bot.life) respawn_ticks=$($bot.respawnTicks)")) {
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
