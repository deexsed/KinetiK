#Requires -Version 7.3
param(
    [Parameter(Mandatory)] [string] $BuildDirectory,
    [ValidateRange(1, 65535)] [int] $Port = 28948,
    [string] $Lineup = (Join-Path $PSScriptRoot 'fleet.lineup.json')
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'fleet-session.ps1')
. (Join-Path $PSScriptRoot 'tdm-bots.ps1')

$forge = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'tools/forge/map/kinetik-forge-map.exe')).Path
$stage = Join-Path $PSScriptRoot "../../temp/phase12/Состав $([guid]::NewGuid().ToString('N'))"
$null = [IO.Directory]::CreateDirectory($stage)
$packages = New-TeamMatchPackage $forge $stage -Moving
$source = (Resolve-Path -LiteralPath $Lineup).Path
if ((Get-Item -LiteralPath $source).Length -gt 65536) { throw 'Lineup exceeds 64 KiB' }
$content = @('--lineup', $source)
$wrong = Join-Path $stage 'Другой состав.lineup.json'
$modified = Get-Content -LiteralPath $source -Raw -Encoding utf8 | ConvertFrom-Json
$modified.vehicles[0].speed = 16
$modified | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $wrong -Encoding utf8NoBOM

Invoke-NetworkSession $BuildDirectory $packages $stage $Port '' $false `
    -ClientFile '../../game/bots/kinetik-bot.exe' -ServerOptions ($content + @('--tdm', '30,3,1')) -Scenario {
        # A valid but different profile must fail before the seat or timer is claimed.
        $bad = Start-SessionChild 'mismatch' $client @($clientPackage, $endpoint, '1', '--lineup', $wrong)
        if (!$bad.Process.WaitForExit(10000) -or !$bad.Process.ExitCode -or !$bad.CopyErr.Wait(5000) -or
            !(Read-NetworkLog (Join-Path $logs 'mismatch.err')).Contains('Disconnected') -or
            (Read-NetworkLog (Join-Path $logs 'server.out')).Contains('match_started_tick=')) {
            throw 'Unexpected result for a different lineup on the same map'
        }
        $bots = @(Start-TdmBots -Content $content)
        Wait-SessionStage $bots 42
        Wait-SessionStage $localServer 10 'match_finished_tick='
        $report = Read-NetworkLog (Join-Path $logs 'server.out')
        foreach ($marker in 'lineup_seat=1 role=Defender speed=12 power=45',
                            'lineup_seat=2 role=Support speed=19 power=30') {
            if (!$report.Contains($marker)) { throw "Missing Studio profile: $marker" }
        }
        $pending = & $server --pending-result $resultDatabase
        if ($LASTEXITCODE -or !$pending) { throw 'Missing persisted lineup result' }
        $record = $pending | ConvertFrom-Json
        $score = $record.scores -join ':'
        if ($record.endReason -ne 'scoreLimit' -or $record.players.Count -ne 2 -or
            !$report.Contains("match_id=$($record.matchId)") -or
            !$report.Contains("match_finished_tick=$($record.finishTick) scores=$($record.scores -join ',') ") -or
            $record.players[0].damageDealt -le 0 -or $record.players[1].damageDealt -le 0) {
            throw 'Unexpected combat statistics for the Studio lineup'
        }
        foreach ($i in 0..1) {
            $result = Read-SessionOutput $bots[$i]
            if (!$result.Contains("profile=$($modified.vehicles[$i].name) role=") -or
                !$result.Contains("score=$score generation=1 ")) {
                throw 'Bot disagrees with the exported profile, map destruction or server result'
            }
        }
        $summary.FinalScore = $score
        $summary.MatchId = $record.matchId
    }
