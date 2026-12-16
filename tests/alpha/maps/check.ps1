#Requires -Version 7.3
param(
    [string] $BuildDirectory = 'builds/phase10-client',
    [string] $MapDirectory = 'temp/phase14/maps',
    [switch] $ReverseLaunch,
    [ValidateSet('tracked','wheeled')] [string] $ReferenceProfile,
    [ValidateRange(1, 65535)] [int] $Port = 29147
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../../network/child-process.ps1')
$results = Join-Path $PSScriptRoot '../../../temp/phase14/map-checks'
foreach ($key in 'depot', 'terrasses') {
    $package = (Resolve-Path -LiteralPath (Join-Path $MapDirectory $key)).Path
    $info = Get-Content -LiteralPath "$package/map.json" -Raw -Encoding utf8 | ConvertFrom-Json
    $lineup = Join-Path $package 'lineup.json'
    $roster = Get-Content -LiteralPath $lineup -Raw -Encoding utf8 | ConvertFrom-Json
    $profiles = $roster.vehicles
    $count = $profiles.Count
    if ($info.id -cne $key -or $info.players -ne $count -or $count -notin (2,12,14,16) -or $info.segments -lt 8) {
        throw "Map metadata and player count disagree on $key"
    }
    # Check the original pairs before a reference profile can mask differences.
    $fields = 'drive','speed','equipment','weapon','skin'
    for ($i = 1; $count -gt 2 -and $i -lt $count; $i += 2) {
        $left = $profiles[$i-1] | Select-Object $fields | ConvertTo-Json -Depth 8
        $right = $profiles[$i] | Select-Object $fields | ConvertTo-Json -Depth 8
        if ($left -cne $right) { throw "Asymmetric configurations at seat $($i+1) on $key" }
    }
    $resultsForMap = Join-Path $results $key
    if ($ReferenceProfile) {
        $reference = $profiles.Where({ $_.drive -eq $ReferenceProfile }, 'First')
        if (!$reference.Count) { throw "No $ReferenceProfile profile on $key" }
        foreach ($profile in $profiles) {
            $profile.equipment = $reference[0].equipment
            $profile.weapon = $reference[0].weapon
        }
        $resultsForMap = Join-Path $resultsForMap "reference-$([guid]::NewGuid().ToString('N'))"
        $null = New-Item -ItemType Directory -Path $resultsForMap
        $lineup = Join-Path $resultsForMap 'lineup.json'
        $roster | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $lineup -Encoding utf8NoBOM
    }
    $rules = if ($count -eq 2) { '30,3,1' } else { '40,15,1' }
    $options = @('--lineup',$lineup,'--tdm',$rules)
    Invoke-NetworkSession $BuildDirectory $package $resultsForMap $Port '' $false `
        -ClientFile '../../game/bots/kinetik-bot.exe' -ServerOptions $options -ServerArchive -Scenario {
            $archive = Join-Path $package 'windows-client.kpak'
            $order = if ($ReverseLaunch) { $count..1 } else { 1..$count }
            $drivers = [object[]]::new($count)
            foreach ($seat in $order) {
                $drivers[$seat - 1] = Start-SessionChild "bot-$seat" $client @($archive, $endpoint, $seat, '--lineup', $lineup)
            }
            Wait-SessionStage $drivers 55
            Wait-SessionStage $localServer 10 'match_finished_tick='
            $report = Read-NetworkLog (Join-Path $logs 'server.out')
            $pending = & $server --pending-result $resultDatabase
            if ($LASTEXITCODE -or !$pending) { throw 'Missing persisted result' }
            $record = $pending | ConvertFrom-Json
            $score = $record.scores -join ':'
            if ($record.mapId -cne $info.mapId -or $record.revision -cne $info.revision -or
                $record.players.Count -ne $count -or !$report.Contains("match_id=$($record.matchId)") -or
                !$report.Contains("match_finished_tick=$($record.finishTick) scores=$($record.scores -join ',') ")) {
                throw "Match identity or score mismatch on $key"
            }
            $generations = [regex]::Matches($report,'destruction_tick=\d+ generation=(\d+)')
            if (!$generations.Count) { throw "No passages opened on $key" }
            $generation = $generations[-1].Groups[1].Value
            $totals = @(0,0)
            $byDrive = @{}
            foreach ($i in 0..($count-1)) {
                $seat = $i + 1
                $profile = $profiles[$i]
                $player = $record.players[$i]
                $peer = Read-SessionOutput $drivers[$i]
                if (!$report.Contains("vehicle_id=$seat uuid=$($profile.entity) ") -or
                    !$peer.Contains("profile=$($profile.name) role=") -or
                    $peer -notmatch "(?m)^seat=$seat score=$score generation=$generation actions=([1-9][0-9]*) result=passed\r?$" -or
                    $player.team -ne ($i % 2) -or $player.seat -ne $seat) {
                    throw "Invalid seat, score or destruction state on $key for seat $seat"
                }
                $actions = [int]$Matches[1]
                $totals[$player.team] += $player.damageDealt
                if (!$byDrive.ContainsKey($profile.drive)) {
                    $byDrive[$profile.drive] = @{ Players=0; Actions=0; Damage=0; Kills=0; Deaths=0 }
                }
                $stats = $byDrive[$profile.drive]
                $stats.Players++
                $stats.Actions += $actions
                $stats.Damage += $player.damageDealt
                $stats.Kills += $player.kills
                $stats.Deaths += $player.deaths
            }
            if ($totals -contains 0) { throw "One team never reached an opponent on $key" }
            $summary.MapId = $info.mapId
            $summary.ReverseLaunch = [bool]$ReverseLaunch
            $summary.ReferenceProfile = $ReferenceProfile
            $summary.ByDrive = $byDrive
            $summary.ServerSha256 = (Get-FileHash -LiteralPath $server).Hash
            $summary.LineupSha256 = (Get-FileHash -LiteralPath $lineup).Hash
            $summary.Revision = $info.revision
            $summary.Score = $score
            $summary.TeamDamage = $totals
            $summary.Generation = $generation
            $summary.Players = $count
        }
}
