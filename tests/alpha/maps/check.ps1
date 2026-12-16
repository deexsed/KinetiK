#Requires -Version 7.3
param(
    [string] $BuildDirectory = 'builds/phase10-client',
    [string] $MapDirectory = 'temp/phase14/maps',
    [switch] $ReverseLaunch,
    [ValidateRange(1, 65535)] [int] $Port = 29147
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../../network/child-process.ps1')
$results = Join-Path $PSScriptRoot '../../../temp/phase14/map-checks'
foreach ($key in 'depot', 'terrasses') {
    $package = (Resolve-Path -LiteralPath (Join-Path $MapDirectory $key)).Path
    $info = Get-Content -LiteralPath "$package/map.json" -Raw -Encoding utf8 | ConvertFrom-Json
    $lineup = Join-Path $package 'lineup.json'
    $profiles = (Get-Content -LiteralPath $lineup -Raw -Encoding utf8 | ConvertFrom-Json).vehicles
    $count = $profiles.Count
    if ($info.id -cne $key -or $info.players -ne $count -or $count -notin (2,12,14,16) -or $info.segments -lt 8) {
        throw "Map metadata and player count disagree on $key"
    }
    $rules = if ($count -eq 2) { '30,3,1' } else { '40,15,1' }
    $options = @('--lineup',$lineup,'--tdm',$rules)
    Invoke-NetworkSession $BuildDirectory $package (Join-Path $results $key) $Port '' $false `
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
            foreach ($i in 0..($count-1)) {
                $seat = $i + 1
                $profile = $profiles[$i]
                $player = $record.players[$i]
                $peer = Read-SessionOutput $drivers[$i]
                if (!$report.Contains("vehicle_id=$seat uuid=$($profile.entity) ") -or
                    !$peer.Contains("profile=$($profile.name) role=") -or
                    $peer -notmatch "seat=$seat score=$score generation=$generation actions=[1-9][0-9]* result=passed" -or
                    $player.team -ne ($i % 2) -or $player.seat -ne $seat) {
                    throw "Invalid seat, score or destruction state on $key for seat $seat"
                }
                if ($count -gt 2 -and $i % 2) {
                    $fields = 'drive','speed','equipment','weapon','skin'
                    $left = $profiles[$i-1] | Select-Object $fields | ConvertTo-Json -Depth 8
                    $right = $profile | Select-Object $fields | ConvertTo-Json -Depth 8
                    if ($left -cne $right) { throw "Asymmetric configurations at seat $seat on $key" }
                }
                $totals[$player.team] += $player.damageDealt
            }
            if ($totals -contains 0) { throw "One team never reached an opponent on $key" }
            $summary.MapId = $info.mapId
            $summary.ReverseLaunch = [bool]$ReverseLaunch
            $summary.ServerSha256 = (Get-FileHash -LiteralPath $server).Hash
            $summary.LineupSha256 = (Get-FileHash -LiteralPath $lineup).Hash
            $summary.Revision = $info.revision
            $summary.Score = $score
            $summary.TeamDamage = $totals
            $summary.Generation = $generation
            $summary.Players = $count
        }
}
