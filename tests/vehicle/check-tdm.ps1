#Requires -Version 7.3
param(
    [Parameter(Mandatory)]
    [string] $BuildDirectory,
    [ValidateRange(1, 65534)]
    [int] $Port = 28832,
    [string] $OutputDirectory = (Join-Path $PSScriptRoot '../../temp/phase11/tdm')
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'fleet-session.ps1')

$forge = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'tools/forge/map/kinetik-forge-map.exe')).Path
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$stage = Join-Path $output "Карта командного боя $([guid]::NewGuid().ToString('N'))"
$null = [IO.Directory]::CreateDirectory($stage)
$packages = New-TeamMatchPackage $forge $stage

foreach ($mode in 'combat', 'draw') {
    $rule = if ($mode -eq 'combat') { '15,2,1' } else { '2,2,1' }
    $sessionPort = if ($mode -eq 'combat') { $Port } else { $Port + 1 }
    $expectedScore = if ($mode -eq 'combat') { '2:0' } else { '0:0' }
    $runLogs = Join-Path $stage $mode
    Invoke-NetworkSession $BuildDirectory $packages $runLogs $sessionPort '' $false -ClientFile 'kinetik-tdm-client.exe' `
        -ServerOptions ($fleet + @('--tdm', $rule)) -Scenario {
            $first = Start-SessionChild 'team-one' $client @($clientPackage, $endpoint, '1', $mode)
            Wait-SessionStage $first 10 'seat=1 waiting=1'
            $second = Start-SessionChild 'team-two' $client @($clientPackage, $endpoint, '2', $mode)
            Wait-SessionStage @($first, $second) 25
            $observer = Start-SessionChild 'late-observer' $client @($clientPackage, $endpoint, '0', $mode)
            Wait-SessionStage $observer 10
            $report = Read-NetworkLog (Join-Path $logs 'server.out')
            $final = [regex]::Matches($report, '(?m)^match_finished_tick=(\d+) scores=(\d+),(\d+) remaining_ticks=(\d+)\s*$')
            if ($final.Count -ne 1) { throw 'Expected exactly one authoritative match result' }
            $fields = $final[0].Groups
            $score = "$($fields[2].Value):$($fields[3].Value)"
            if ($score -cne $expectedScore) { throw "Unexpected server score $score" }
            $generation = if ($mode -eq 'combat') { 1 } else { 0 }
            # Reopen from a separate process twice. A missing acknowledgement must
            # preserve the exact result, even after every player has disconnected.
            $pending = & $server --pending-result $resultDatabase
            if ($LASTEXITCODE -or !$pending) { throw 'Missing persisted result' }
            $retry = & $server --pending-result $resultDatabase
            if ($LASTEXITCODE -or $retry -cne $pending) { throw 'Result changed before acknowledgement' }
            $record = $pending | ConvertFrom-Json
            $expectedKills = if ($mode -eq 'combat') { 2 } else { 0 }
            $cause = if ($mode -eq 'combat') { 'scoreLimit' } else { 'timeLimit' }
            if (!$report.Contains("match_id=$($record.matchId)") -or
                !$report.Contains("map=$($record.mapId) revision=$($record.revision)") -or
                $record.finishTick -ne [long] $fields[1].Value -or $record.remainingTicks -ne [int] $fields[4].Value -or
                ($record.scores -join ':') -cne $score -or $record.endReason -cne $cause -or
                $record.players.Count -ne 2 -or $record.players[0].kills -ne $expectedKills -or
                $record.players[1].deaths -ne $expectedKills -or $record.players[0].damageDealt -ne (100 * $expectedKills)) {
                throw 'Persisted result does not match the completed session'
            }
            $summary.MatchId = $record.matchId
            $summary.FinalScore = $score
            $summary.RemainingTicks = [int] $fields[4].Value
            foreach ($peer in $first, $second, $observer) {
                $result = Read-SessionOutput $peer
                if (!$result.Contains("score=$score ") -or
                    !$result.Contains("remaining_ticks=$($summary.RemainingTicks) generation=$generation ")) {
                    throw "$($peer.Role) disagrees with the server result or destruction state"
                }
            }
        }
}
