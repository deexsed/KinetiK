#Requires -Version 7.3
[CmdletBinding(DefaultParameterSetName = 'Build')]
param(
    [Parameter(Mandatory)] [string] $BuildDirectory,
    [Parameter(ParameterSetName = 'Package', Mandatory)] [string] $PackageDirectory,
    [Parameter(ParameterSetName = 'Build')] [ValidateSet('Alley', 'Pavilion', 'Tower', 'Bridge', 'Slope')] [string] $Route = 'Alley',
    [string] $Lineup,
    [switch] $Teams,
    [switch] $CloseAfterMatch,
    [ValidateRange(1, 65535)] [int] $Port = 28944
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'fleet-session.ps1')
. (Join-Path $PSScriptRoot 'tdm-bots.ps1')

$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
$run = Join-Path $PSScriptRoot "../../temp/phase12/bots-$([guid]::NewGuid().ToString('N'))"
$package = if ($PackageDirectory) {
    (Resolve-Path -LiteralPath $PackageDirectory).Path
} else {
    & (Join-Path $PSScriptRoot 'build-bot-arena.ps1') -BuildDirectory $build -OutputDirectory $run -Teams:$Teams -Route $Route
}
$parts = @(Get-FleetParts $package)
$content = @()
$assignments = if ($Teams) { $teamFleet } else { $fleet }
$seats = $assignments.Count / 2
$owners = @(for ($i = 1; $i -lt $parts.Count; $i += 2) { ($parts[$i] -split ':')[1] })
if (($owners | Sort-Object -Unique).Count -ne $seats) {
    throw 'The number of vehicles in this package does not match the requested team size'
}
if ($Lineup) {
    $content = @('--lineup', (Resolve-Path -LiteralPath $Lineup).Path)
    $assignments = $content
}

Invoke-NetworkSession $build $package $run $Port '' $false `
    -ClientFile '../../apps/sandbox/kinetik-sandbox-vulkan.exe' `
    -ServerOptions ($assignments + @('--tdm', '90,5,3')) -Scenario {
        $observer = Start-SessionChild 'observer' $client (@('--map', $clientPackage, '--connect', $endpoint) + $parts + $content)
        Wait-SessionStage $observer 90 'network_frame_ready=1'
        $bots = @(Start-TdmBots -Content $content -ExpectedSeats $seats)
        Write-Host 'Watching the match. Close the Sandbox window to stop the local session.'
        $elapsed = [Diagnostics.Stopwatch]::StartNew()
        $finished = $false
        while (!$observer.Process.WaitForExit(250)) {
            if ($localServer.Process.HasExited) { throw "Local server exited with code $($localServer.Process.ExitCode)" }
            if ($finished) { continue }
            foreach ($bot in $bots) {
                if ($bot.Process.HasExited -and $bot.Process.ExitCode -ne 0) {
                    throw "$($bot.Role) exited with code $($bot.Process.ExitCode)"
                }
            }
            if ($elapsed.Elapsed.TotalSeconds -gt 110) { throw 'Bots did not finish within the session deadline' }
            if (!($bots | Where-Object { !$_.Process.HasExited })) {
                Wait-SessionStage $bots 5
                Wait-SessionStage $localServer 10 'match_finished_tick='
                $finished = $true
                if ($CloseAfterMatch) {
                    if (!$observer.Process.WaitForExit(3000) -and !$observer.Process.CloseMainWindow()) {
                        throw 'Could not close the observer window'
                    }
                    Wait-SessionStage $observer 10
                }
            }
        }
        if ($observer.Process.ExitCode -ne 0) { throw "Sandbox exited with code $($observer.Process.ExitCode)" }

        if (!$observer.CopyOut.Wait(5000)) { throw 'Timed out reading observer output' }
        $report = Read-NetworkLog (Join-Path $logs 'observer.out')
        $summary.RenderedFrames = Get-SessionCoordinate $report 'frames' 'observer'
        $summary.ValidationErrors = Get-SessionCoordinate $report 'validation_errors' 'observer'
        if ($summary.ValidationErrors) { throw 'Sandbox reported Vulkan validation errors' }

        $pending = & $server --pending-result $resultDatabase
        if ($LASTEXITCODE) { throw 'Failed to read the match result' }
        $summary.CompletedMatch = [bool] $pending
        if ($finished -and !$pending) { throw 'Missing completed bot match in the local database' }
        if ($pending) {
            $result = $pending | ConvertFrom-Json
            $summary.MatchId = $result.matchId
            $summary.FinalScore = $result.scores -join ':'
            $summary.EndReason = $result.endReason
            $summary.Players = $result.players
            foreach ($bot in $bots) {
                if ($bot.Process.HasExited -and !(Read-SessionOutput $bot).Contains("score=$($summary.FinalScore) ")) {
                    throw "$($bot.Role) disagrees with the persisted result"
                }
            }
        }
    }
