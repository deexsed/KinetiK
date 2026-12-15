$tdmCases = @(
    @{ Mode = 'combat'; Rule = '15,2,1'; Seats = 2; Kills = @(2,0); Cause = 'scoreLimit' }
    @{ Mode = 'draw'; Rule = '2,2,1'; Seats = 2; Kills = @(0,0); Cause = 'timeLimit' }
    @{ Mode = 'full'; Rule = '15,8,10'; Seats = 16; Kills = @(1,0); Cause = 'scoreLimit' }
    @{ Mode = 'moving'; Rule = '7,2,1'; Seats = 2; Kills = @(0,1); Cause = 'timeLimit' }
    @{ Mode = 'shield'; Rule = '15,2,1'; Shield = '10,50'; Seats = 2; Kills = @(2,0); Cause = 'scoreLimit' }
)

function Assert-TdmResult([hashtable] $Case, [string] $Report, $Record) {
    $mode = $case.Mode
    $seats = $case.Seats
    $expectedScore = ($case.Kills | ForEach-Object { $_ * ($seats / 2) }) -join ':'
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
    if (!$report.Contains("match_id=$($record.matchId)") -or
        !$report.Contains("map=$($record.mapId) revision=$($record.revision)") -or
        $record.finishTick -ne [long] $fields[1].Value -or $record.remainingTicks -ne [int] $fields[4].Value -or
        ($record.scores -join ':') -cne $score -or $record.endReason -cne $case.Cause -or
        $record.players.Count -ne $seats) {
        throw 'Persisted result does not match the completed session'
    }
    $duration, $limit, $delay = [int[]] ($case.Rule -split ',')
    $winner = if ($case.Kills[0] -gt $case.Kills[1]) { 0 } elseif ($case.Kills[1] -gt $case.Kills[0]) { 1 }
    if ($record.mode -cne 'tdm' -or $record.schemaVersion -ne 1 -or
        !$record.PSObject.Properties['winner'] -or $record.winner -ne $winner -or
        $record.config.durationTicks -ne 60 * $duration -or $record.config.scoreLimit -ne $limit -or
        $record.config.respawnDelayTicks -ne 60 * $delay) {
        throw 'Wrong TDM winner, schema or mode configuration'
    }
    # A deciding point stops play before the timer advances on that step.
    $starts = [regex]::Matches($report, '(?m)^match_started_tick=(\d+)\s*$')
    $decidingStep = [int] ($case.Cause -eq 'scoreLimit')
    if ($starts.Count -ne 1 -or
        $record.finishTick - [long] $starts[0].Groups[1].Value + $record.remainingTicks -ne 60 * $duration + $decidingStep) {
        throw 'Match clock does not agree with the server start and finish ticks'
    }
    foreach ($seat in 1..$seats) {
        $player = $record.players[$seat - 1]
        $team = ($seat - 1) % 2
        $kills = $case.Kills[$team]
        $deaths = $case.Kills[1 - $team]
        $down = $deaths -gt 0 -and $case.Cause -eq 'scoreLimit'
        $health = if ($down) { 0 } else { 100 }
        if ($player.health -ne $health -or $player.life -ne ($deaths - [int] $down) -or
            ($down -and ($player.respawnTicks -lt 1 -or $player.respawnTicks -gt 60 * $delay)) -or
            (!$down -and $player.respawnTicks -ne 0)) {
            throw "Unexpected final health or respawn state for seat $seat"
        }
        if ($player.seat -ne $seat -or $player.team -ne $team -or $player.kills -ne $kills -or
            $player.deaths -ne $deaths -or $player.damageDealt -ne (100 * $kills)) {
            throw "Unexpected persisted statistics for seat $seat"
        }
    }
    return $generation
}
