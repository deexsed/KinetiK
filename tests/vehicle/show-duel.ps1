#Requires -Version 7.3
# Supply the package produced by build-btr-fleet.ps1 -Duel.
param(
    [Parameter(Mandatory)] [string] $BuildDirectory,
    [Parameter(Mandatory)] [string] $PackageDirectory,
    [ValidateRange(1, 65535)] [int] $Port = 28943
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'fleet-session.ps1')
. (Join-Path $PSScriptRoot 'tdm-results.ps1')

Add-Type -AssemblyName System.Windows.Forms
$area = [Windows.Forms.Screen]::PrimaryScreen.WorkingArea
# Fit two 16:10 clients side by side, allowing space for window borders and titles.
$units = [Math]::Floor([Math]::Min(75.0, [Math]::Min(($area.Width - 64) / 32, ($area.Height - 80) / 10)))
if ($units -lt 7) { throw 'Primary display is too small for two Sandbox windows' }
$size = "$($units * 16)x$($units * 10)"
$bindings = @(Get-FleetParts $PackageDirectory)
$fleet[2] = Get-FleetWheeledFlag $bindings
$case = @{ Mode = 'duel'; Rule = '30,3,3'; Seats = 2; Kills = @(2,1); Cause = 'timeLimit' }
$output = Join-Path $PSScriptRoot '../../temp/phase11/duel-runs'
Invoke-NetworkSession $BuildDirectory $PackageDirectory $output $Port '' $false `
    -ClientFile '../../apps/sandbox/kinetik-sandbox-vulkan.exe' -ServerOptions ($fleet + @('--tdm', $case.Rule)) -Scenario {
        $arguments = @('--map', $clientPackage, '--connect', $endpoint, '--duel', '--size', $size) + $bindings
        $drivers = foreach ($seat in 1..2) {
            Start-SessionChild "seat-$seat" $client ($arguments + @('--vehicle', [string] $seat))
        }
        Wait-SessionStage $drivers 65
        Wait-SessionStage $localServer 10 'match_finished_tick='
        $report = Read-NetworkLog (Join-Path $logs 'server.out')
        $pending = & $server --pending-result $resultDatabase
        if ($LASTEXITCODE -or !$pending) { throw 'Missing persisted duel result' }
        $record = $pending | ConvertFrom-Json
        $summary.Generation = Assert-TdmResult $case $report $record
        $events = [regex]::Matches($report, '(?m)^destruction_tick=\d+ generation=(\d+)\s*$')
        if ($events.Count -ne 1 -or $events[0].Groups[1].Value -ne '1' -or $record.remainingTicks -ne 0) {
            throw 'Expected one gate destruction and a completed countdown'
        }
        $summary.MatchId = $record.matchId
        $summary.FinalScore = $record.scores -join ':'
        $summary.EndReason = $record.endReason
        $summary.WindowSize = $size
        $summary.RenderedFrames = [ordered]@{}
        foreach ($driver in $drivers) {
            $role = $driver.Role
            if (!$driver.CopyOut.Wait(5000)) { throw "Timed out reading $role output" }
            $log = Read-NetworkLog (Join-Path $logs "$role.out")
            $outcome = if ($role -eq 'seat-1') { 'VICTORY' } else { 'DEFEAT' }
            $display = Get-SessionCoordinate $log 'display' $role
            if ($display -le 0 -or $display -ne (Get-SessionCoordinate $log 'primary_display' $role)) {
                throw "$role was not on the primary display"
            }
            foreach ($field in 'network_frame_ready', 'duel_moved', 'duel_turned') {
                if ((Get-SessionCoordinate $log $field $role) -ne 1) { throw "Failed $field for $role" }
            }
            if ($log -cnotmatch "\bduel_final=$($summary.FinalScore) result=$outcome\b" -or
                (Get-SessionCoordinate $log 'validation_errors' $role) -ne 0) {
                throw "$role did not render the expected outcome without validation errors"
            }
            $summary.RenderedFrames[$role] = Get-SessionCoordinate $log 'frames' $role
        }
    }
