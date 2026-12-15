#Requires -Version 7.3
# Vehicle 0 follows both automated drivers. Vehicles 1 and 2 accept local
# keyboard input. A frame count of zero keeps the view open until closed.
param(
    [Parameter(Mandatory)] [string] $BuildDirectory,
    [Parameter(Mandatory)] [string] $PackageDirectory,
    [ValidateRange(1, 65535)] [int] $Port = 28942,
    [ValidateRange(0, 2147483647)] [int] $Frames = 0,
    [ValidateRange(0, 2)] [int] $Vehicle = 0,
    [ValidateSet('clean','dusty','wet')] [string] $HullSurface
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'fleet-session.ps1')

$sandbox = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'apps/sandbox/kinetik-sandbox-vulkan.exe')).Path
$bindings = Get-FleetParts $PackageDirectory
$fleet[2] = Get-FleetWheeledFlag $bindings

$output = Join-Path $PSScriptRoot '../../temp/phase9/visual'
Invoke-NetworkSession $BuildDirectory $PackageDirectory $output $Port '' $false -ClientFile 'kinetik-fleet-client.exe' -ServerOptions $fleet -Scenario {
    $summary.Vehicle = $Vehicle
    $summary.Frames = $Frames
    $summary.SandboxSha256 = (Get-FileHash -LiteralPath $sandbox -Algorithm SHA256).Hash
    $arguments = @('--map', $clientPackage, '--connect', $endpoint) + $bindings
    if ($HullSurface) { $arguments += @('--hull-surface', $HullSurface.ToLowerInvariant()) }
    if ($Vehicle) { $arguments += @('--vehicle', [string] $Vehicle) }
    if ($Frames) { $arguments += [string] $Frames }
    $view = Start-SessionChild 'sandbox' $sandbox $arguments
    $viewLog = Join-Path $logs 'sandbox.out'
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $drivers = @()
    $ready = $false
    while (!$view.Process.WaitForExit(50)) {
        if ($localServer.Process.HasExited) { throw "Local server exited with code $($localServer.Process.ExitCode)" }
        if (!$ready) {
            if ($clock.Elapsed.TotalSeconds -gt 30) { throw 'Timed out waiting for the first network frame' }
            $ready = (Read-NetworkLog $viewLog).Contains('network_frame_ready=1')
            if ($ready -and !$Vehicle) {
                # Give spectators a moment to see the starting grid before launch.
                if (!$view.Process.WaitForExit(800)) { $drivers = @(Start-FleetDrivers) }
            }
        }
        foreach ($driver in $drivers) {
            if ($driver.Process.HasExited -and $driver.Process.ExitCode) {
                throw "$($driver.Role) exited with code $($driver.Process.ExitCode)"
            }
        }
    }
    if ($view.Process.ExitCode) {
        if (!$view.CopyErr.Wait(5000)) { throw 'Timed out reading Sandbox diagnostics' }
        throw "Sandbox exited with code $($view.Process.ExitCode). $(Read-NetworkLog (Join-Path $logs 'sandbox.err'))"
    }
    if (!$view.CopyOut.Wait(5000)) { throw 'Timed out reading Sandbox output' }
    $report = Read-NetworkLog $viewLog
    if (!$report.Contains('network_frame_ready=1') -or $report -cnotmatch '(?m)^validation_errors=0\s*$') {
        throw 'Sandbox did not present a network frame and complete Vulkan validation'
    }
    $summary.RenderedFrames = Get-SessionCoordinate $report 'frames' 'sandbox'
    foreach ($driver in $drivers) {
        # Closing the window early is supported. The shared session owns and
        # stops drivers that have not completed their demonstration yet.
        if ($driver.Process.HasExited) { $null = Read-SessionOutput $driver }
    }
}
