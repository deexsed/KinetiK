#Requires -Version 7.3
param(
    [Parameter(Mandatory)]
    [string] $BuildDirectory,
    [ValidateRange(50, 100)]
    [int] $RenderPercent = 100,
    [ValidateRange(184, 4096)]
    [int] $Width = 960,
    [ValidateRange(104, 4096)]
    [int] $Height = 600,
    [ValidateRange(1, 65535)]
    [int] $Port = 28838,
    [string] $OutputDirectory = (Join-Path $PSScriptRoot "../../temp/phase11/Проверка HUD $([guid]::NewGuid().ToString('N'))")
)

$ErrorActionPreference = 'Stop'
if (!$IsWindows) { throw 'This test requires Windows and an interactive desktop session.' }
. (Join-Path $PSScriptRoot 'fleet-session.ps1')

Add-Type -AssemblyName System.Drawing.Common
if (-not ('Kinetik.HudCapture' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

namespace Kinetik {
    public static class HudCapture {
        [StructLayout(LayoutKind.Sequential)]
        public struct Rect { public int Left, Top, Right, Bottom; }

        [DllImport("user32.dll")]
        public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
        [DllImport("user32.dll")]
        public static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
        [DllImport("user32.dll")]
        public static extern bool GetClientRect(IntPtr window, out Rect rect);
        [DllImport("user32.dll")]
        public static extern IntPtr GetForegroundWindow();
        [DllImport("user32.dll")]
        public static extern bool PostMessageW(IntPtr window, uint message, UIntPtr key, IntPtr flags);
        [DllImport("user32.dll")]
        public static extern bool PrintWindow(IntPtr window, IntPtr context, uint flags);
    }
}
'@
}

function Wait-HudTitles([object[]] $Peers, [string[]] $Patterns, [int] $TimeoutSeconds) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $seen = @{}
    while ($clock.Elapsed.TotalSeconds -lt $TimeoutSeconds) {
        if ($localServer.Process.HasExited) {
            throw "Local server exited with code $($localServer.Process.ExitCode)"
        }
        for ($i = 0; $i -lt $Peers.Count; ++$i) {
            $peer = $Peers[$i]
            $peer.Process.Refresh()
            if ($peer.Process.HasExited) {
                $diagnostic = Read-NetworkLog (Join-Path $logs "$($peer.Role).err")
                throw "$($peer.Role) exited with code $($peer.Process.ExitCode). $diagnostic"
            }
            $title = $peer.Process.MainWindowTitle
            if ($peer.Process.MainWindowHandle -ne [IntPtr]::Zero -and $title -cmatch $Patterns[$i]) {
                $seen[$peer.Role] = $title
            }
        }
        if ($seen.Count -eq $Peers.Count) { return $seen }
        Start-Sleep -Milliseconds 25
    }
    $actual = ($Peers | ForEach-Object { "$($_.Role) '$($_.Process.MainWindowTitle)'" }) -join ', '
    throw "Timed out waiting for TDM window titles. Last titles: $actual"
}

function Test-VehiclePaint($Bitmap, [string] $Phase) {
    # In the two-car fixture the camera behind Team 2 sees its roof farther
    # up the window and Team 1's roof in the foreground. Measure offsets
    # from the centre in units of the shorter side to preserve the framing
    # across different window sizes, aspect ratios and DPI.
    $cx = $Bitmap.Width * 0.5
    $cy = $Bitmap.Height * 0.5
    $extent = [Math]::Min($Bitmap.Width, $Bitmap.Height)
    $step = @(foreach ($i in -2..2) { $i * 0.006 })
    $cyan = $orange = $graphite = $floor = 0
    foreach ($dy in $step) {
        $nearY = [int] [Math]::Floor($cy + (0.22 + $dy) * $extent)
        $farY = [int] [Math]::Floor($cy + (0.05 + $dy) * $extent)
        foreach ($dx in $step) {
            $nearX = [int] [Math]::Floor($cx + (-0.17 + $dx) * $extent)
            $farX = [int] [Math]::Floor($cx + (-0.02 + $dx) * $extent)
            $floorX = [int] [Math]::Floor($cx + (0.20 + $dx) * $extent)
            if ($nearX -lt 0 -or $farX -lt 0 -or $floorX -ge $Bitmap.Width) { return $false }
            $near = $Bitmap.GetPixel($nearX, $nearY)
            $far = $Bitmap.GetPixel($farX, $farY)
            $road = $Bitmap.GetPixel($floorX, $farY)
            if ($near.B -ge 120 -and ($near.B - $near.R) -ge 45 -and ($near.G - $near.R) -ge 30) { ++$cyan }
            if ($far.R -ge 145 -and ($far.R - $far.G) -ge 24 -and ($far.G - $far.B) -ge 18) { ++$orange }
            if ($far.R -ge 22 -and $far.B -le 115 -and $far.R -le $far.G -and $far.G -le $far.B -and
                ($far.B - $far.R) -le 38 -and ($road.G - $far.G) -ge 40) { ++$graphite }
            if ($road.R -ge 130 -and $road.G -ge 130) { ++$floor }
        }
    }
    # Require an area of paint rather than a chance match on a polygon edge.
    return $cyan -ge 18 -and $(if ($Phase -eq 'damaged') { $orange -ge 18 } else { $floor -ge 18 -and $graphite -ge 18 })
}

# Window title changes precede presentation. Verify the corresponding HUD
# and, during combat, the vehicle paint before saving the actual client pixels.
function Test-HudFrame($Bitmap, [string] $Phase, [string] $Role) {
    $cx = [int] [Math]::Floor($Bitmap.Width / 2)
    $maxScale = [Math]::Min($Bitmap.Width / 184, $Bitmap.Height / 104)
    for ($unit = 1; $unit -le $maxScale; ++$unit) {
        $left = $Bitmap.GetPixel(($cx - 61 * $unit), (5 * $unit))
        $right = $Bitmap.GetPixel(($cx + 61 * $unit), (5 * $unit))
        if ($left.B -lt 210 -or $left.R -gt 110 -or $right.R -lt 210 -or $right.B -gt 130) { continue }
        $strip = $Bitmap.GetPixel(($cx - 40 * $unit), ($Bitmap.Height - 11 * $unit))
        $blue = $strip.B -gt 210 -and $strip.R -lt 110
        $orange = $strip.R -gt 210 -and $strip.B -lt 130
        if ($Phase -in 'hit', 'miss', 'blocked') {
            # Verify the left glyph of the status at native overlay resolution.
            $scale = [Math]::Min(2 * $unit, [Math]::Floor(($Bitmap.Height / 2 - 44 * $unit) / 7))
            if ($Phase -eq 'blocked') {
                $rows = 17,17,17,21,21,27,17 # W
                $scale = $unit
                $length = 'WAITING FOR SPAWN'.Length
            } else {
                $rows = if ($Phase -eq 'hit') { 17,17,17,31,17,17,17 } else { 17,27,21,21,17,17,17 }
                $length = $Phase.Length
            }
            $x0 = $cx - [int] [Math]::Floor((6 * $length - 1) * $scale / 2)
            for ($row = 0; $row -lt 7; ++$row) {
                $bits = 0
                for ($col = 0; $col -lt 5; ++$col) {
                    $pixel = $Bitmap.GetPixel(($x0 + $scale * $col), (39 * $unit + $scale * $row))
                    if ($pixel.R -gt 210 -and $pixel.G -gt 210 -and $pixel.B -gt 210) {
                        $bits = $bits -bor (16 -shr $col)
                    }
                }
                if ($bits -ne $rows[$row]) { return $false }
            }
            if ($Phase -eq 'blocked') { return !$orange -and !$blue -and $strip.R -lt 130 }
            return $blue
        }
        if ($Phase -eq 'damaged') {
            $end = $Bitmap.GetPixel(($cx + 25 * $unit), ($Bitmap.Height - 11 * $unit))
            return $orange -and $end.R -lt 130 -and (Test-VehiclePaint $Bitmap $Phase)
        }
        if ($Phase -eq 'respawn') {
            $empty = $Bitmap.GetPixel(($cx + 40 * $unit), ($Bitmap.Height - 11 * $unit))
            return !$orange -and !$blue -and $empty.R -lt 130 -and $strip.R -lt 130 -and (Test-VehiclePaint $Bitmap $Phase)
        }
        if ($Phase -eq 'finished') {
            if ($blue -or $orange) { return $false }
        } elseif (($Role -eq 'team-one' -and !$blue) -or ($Role -eq 'team-two' -and !$orange)) {
            return $false
        }
        for ($x = $cx - 29 * $unit; $x -lt $cx + 29 * $unit; $x += $unit) {
            $clock = $Bitmap.GetPixel($x, (9 * $unit))
            if ($clock.R -gt 210) {
                return $(if ($Phase -eq 'playing') { $clock.G -lt 180 } else { $clock.G -gt 210 })
            }
        }
    }
    return $false
}

function Save-HudFrame($Peer, [string] $Path, [string] $TitlePattern, [string] $Phase) {
    $Peer.Process.Refresh()
    $window = $Peer.Process.MainWindowHandle
    [uint32] $owner = 0
    if ($window -eq [IntPtr]::Zero -or
        ![Kinetik.HudCapture]::GetWindowThreadProcessId($window, [ref] $owner) -or $owner -ne $Peer.Process.Id) {
        throw "No window owned by $($Peer.Role)"
    }
    if ($Peer.Process.MainWindowTitle -cnotmatch $TitlePattern) {
        throw "$($Peer.Role) left the expected phase before capture"
    }
    # Query and capture the client pixels at the same DPI. Never read the screen.
    $previousDpi = [Kinetik.HudCapture]::SetThreadDpiAwarenessContext([IntPtr] (-4))
    try {
        $rect = [Kinetik.HudCapture+Rect]::new()
        if (![Kinetik.HudCapture]::GetClientRect($window, [ref] $rect) -or $rect.Right -lt 2 -or $rect.Bottom -lt 2) {
            throw "Could not get the size of $($Peer.Role)'s window"
        }
        $bitmap = [Drawing.Bitmap]::new($rect.Right, $rect.Bottom, [Drawing.Imaging.PixelFormat]::Format32bppRgb)
        try {
            $clock = [Diagnostics.Stopwatch]::StartNew()
            do {
                $drawing = [Drawing.Graphics]::FromImage($bitmap)
                try {
                    $context = $drawing.GetHdc()
                    try {
                        # PW_CLIENTONLY | PW_RENDERFULLCONTENT
                        if (![Kinetik.HudCapture]::PrintWindow($window, $context, 3)) {
                            throw "PrintWindow failed for $($Peer.Role)"
                        }
                    } finally {
                        $drawing.ReleaseHdc($context)
                    }
                } finally {
                    $drawing.Dispose()
                }
                if (Test-HudFrame $bitmap $Phase $Peer.Role) { break }
                if ($clock.ElapsedMilliseconds -gt 1500) {
                    throw "No matching Vulkan HUD or vehicle paint for $($Peer.Role) in phase $Phase"
                }
                Start-Sleep -Milliseconds 25
            } while ($true)
            $Peer.Process.Refresh()
            if ($Peer.Process.MainWindowHandle -ne $window -or $Peer.Process.MainWindowTitle -cnotmatch $TitlePattern) {
                throw "$($Peer.Role) left the expected phase during capture"
            }
            $bitmap.Save($Path, [Drawing.Imaging.ImageFormat]::Png)
        } finally {
            $bitmap.Dispose()
        }
    } finally {
        if ($previousDpi -ne [IntPtr]::Zero) {
            $null = [Kinetik.HudCapture]::SetThreadDpiAwarenessContext($previousDpi)
        }
    }
}

$forge = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'tools/forge/map/kinetik-forge-map.exe')).Path
$sandbox = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'apps/sandbox/kinetik-sandbox-vulkan.exe')).Path
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$stage = [IO.Directory]::CreateDirectory((Join-Path $output "Матч $([guid]::NewGuid().ToString('N'))")).FullName
$packages = New-TeamMatchPackage $forge $stage -HudFixture
$arguments = @('--size', "${Width}x${Height}", '--render-scale', [string] $RenderPercent)

function Complete-HudSession([object[]] $Peers) {
    foreach ($peer in $Peers) {
        if (!$peer.Process.CloseMainWindow()) { throw "Could not close $($peer.Role)'s Sandbox window" }
    }
    Wait-SessionStage $Peers 10
    foreach ($peer in $Peers) {
        if (!$peer.CopyOut.Wait(5000)) { throw "Timed out draining $($peer.Role) output" }
        $report = Read-NetworkLog (Join-Path $logs "$($peer.Role).out")
        # Team 2 sees both vehicles. Their different paints must share the same material batch.
        if ($peer.Role -eq 'team-two' -and $report -cnotmatch '\brendered_meshes=1 rendered_instances=3 draw_calls_per_frame=1\b') {
            throw "Unexpected draw count for the shared two-team mesh"
        }
        if (!$report.Contains('network_frame_ready=1') -or $report -cnotmatch '(?m)^validation_errors=0\s*$') {
            throw "$($peer.Role) did not present a network frame and complete Vulkan validation"
        }
    }
}

Invoke-NetworkSession $BuildDirectory $packages $stage $Port '' $false -ClientFile 'kinetik-tdm-client.exe' `
    -ServerOptions ($fleet + @('--tdm', '4,2,1')) -Scenario {
        $summary.RenderPercent = $RenderPercent
        $summary.WindowSize = "${Width}x${Height}"
        $summary.Titles = [ordered]@{}
        $summary.Images = [ordered]@{}
        $captureErrors = [Collections.Generic.List[string]]::new()
        $options = $arguments + @('--map', $clientPackage, '--connect', $endpoint)
        $titlePrefix = '^KinetiK - TDM \| Team 1 0 - 0 Team 2 \(limit 2\) \| '
        $waiting = $titlePrefix + '0:04 \| Waiting for players \| You: Team 1 \| HP 100$'
        $playing = @(foreach ($team in 1..2) { $titlePrefix + "0:0[1-4] \| You: Team $team \| HP 100$" })
        $finished = @(foreach ($team in 1..2) { $titlePrefix + "0:00 \| DRAW \| You: Team $team \| HP 100$" })

        $capture = {
            param($Peer, [string] $Phase, [string] $TitlePattern)
            $name = "$Phase-$($Peer.Role)"
            $image = Join-Path $logs "$name.png"
            try {
                Save-HudFrame $Peer $image $TitlePattern $Phase
                $summary.Images[$name] = $image
            } catch {
                $captureErrors.Add($_.Exception.Message)
                Write-Warning $_.Exception.Message
            }
        }
        $first = Start-SessionChild 'team-one' $sandbox ($options + @('--vehicle', '1'))
        Wait-SessionStage $first 30 'network_frame_ready=1'
        $summary.Titles.Waiting = Wait-HudTitles @($first) @($waiting) 10
        & $capture $first 'waiting' $waiting

        $second = Start-SessionChild 'team-two' $sandbox ($options + @('--vehicle', '2'))
        Wait-SessionStage $second 30 'network_frame_ready=1'
        $peers = @($first, $second)
        $summary.Titles.Playing = Wait-HudTitles $peers $playing 15
        for ($i = 0; $i -lt $peers.Count; ++$i) { & $capture $peers[$i] 'playing' $playing[$i] }
        $summary.Titles.Finished = Wait-HudTitles $peers $finished 15
        for ($i = 0; $i -lt $peers.Count; ++$i) { & $capture $peers[$i] 'finished' $finished[$i] }

        Complete-HudSession $peers
        if ($captureErrors.Count) {
            $summary.CaptureErrors = $captureErrors
            throw "Window captures failed: $($captureErrors -join '; ')"
        }
    }


# An ordinary Sandbox observes a complete life cycle against a scripted driver.
Invoke-NetworkSession $BuildDirectory $packages $stage $Port '' $false -ClientFile 'kinetik-tdm-client.exe' `
    -ServerOptions ($fleet + @('--tdm', '15,2,1')) -Scenario {
        $summary.Images = [ordered]@{}
        $summary.Titles = [ordered]@{}
        $options = $arguments + @('--map', $clientPackage, '--connect', $endpoint, '--vehicle', '2')
        $viewer = Start-SessionChild 'team-two' $sandbox $options
        Wait-SessionStage $viewer 30 'network_frame_ready=1'
        $driver = Start-SessionChild 'team-one' $client @($clientPackage, $endpoint, '1', 'hud')
        $checks = [ordered]@{
            damaged = 'Team 1 0 - 0 Team 2 .+ You: Team 2 \| HP 50$'
            respawn = 'Team 1 1 - 0 Team 2 .+ HP 0 \| Respawn in 1s$'
            finished = 'Team 1 2 - 0 Team 2 .+ DEFEAT \| You: Team 2 \| HP 0$'
        }
        foreach ($phase in $checks.Keys) {
            $pattern = $checks[$phase]
            $summary.Titles[$phase] = Wait-HudTitles @($viewer) @($pattern) 10
            $path = Join-Path $logs "$phase-team-two.png"
            Save-HudFrame $viewer $path $pattern $phase
            $summary.Images[$phase] = $path
        }
        Wait-SessionStage $driver 10
        $null = Read-SessionOutput $driver
        Complete-HudSession @($viewer)
    }

# Deliver Space only to the test window. Never inject desktop-wide input.
function Send-HudContact($Peer) {
    $Peer.Process.Refresh()
    $window = $Peer.Process.MainWindowHandle
    [uint32] $owner = 0
    if ([Kinetik.HudCapture]::GetForegroundWindow() -ne $window) {
        throw 'The Sandbox driver lost keyboard focus during the contact test'
    }
    if (!$window -or ![Kinetik.HudCapture]::GetWindowThreadProcessId($window, [ref] $owner) -or
        $owner -ne $Peer.Process.Id -or
        ![Kinetik.HudCapture]::PostMessageW($window, 0x100, 32, 0x00390001) -or
        ![Kinetik.HudCapture]::PostMessageW($window, 0x101, 32, 0xC0390001u)) {
        throw 'Could not send Space to the test driver'
    }
}

$blockedStage = [IO.Directory]::CreateDirectory((Join-Path $stage 'Занятая точка')).FullName
$blockedPackages = New-TeamMatchPackage $forge $blockedStage -BlockedSpawn
Invoke-NetworkSession $BuildDirectory $blockedPackages $blockedStage $Port '' $false -ClientFile 'kinetik-tdm-client.exe' `
    -ServerOptions ($fleet + @('--tdm', '15,2,3')) -Scenario {
        $options = $arguments + @('--map', $clientPackage, '--connect', $endpoint)
        $target = Start-SessionChild 'blocked-driver' $sandbox ($options + @('--vehicle', '2'))
        Wait-SessionStage $target 30 'network_frame_ready=1'
        $driver = Start-SessionChild 'team-one' $sandbox ($options + @('--vehicle', '1'))
        Wait-SessionStage $driver 30 'network_frame_ready=1'
        $null = Wait-HudTitles @($driver) @('0:1[0-5] \| You: Team 1 \| HP 100$') 5
        Send-HudContact $driver
        $null = Wait-HudTitles @($driver, $target) @(' \| HIT$', 'Team 2 \| HP 50$') 3
        Save-HudFrame $driver (Join-Path $logs 'hit.png') ' \| HIT$' 'hit'
        $null = Wait-HudTitles @($driver) @('Team 1 \| HP 100$') 3
        Send-HudContact $driver
        $null = Wait-HudTitles @($driver, $target) @(' \| HIT$', 'HP 0 \| Respawn in [1-3]s$') 3
        $null = Wait-HudTitles @($driver) @('Team 1 \| HP 100$') 3
        Send-HudContact $driver
        $null = Wait-HudTitles @($driver) @(' \| MISS$') 3
        Save-HudFrame $driver (Join-Path $logs 'miss.png') ' \| MISS$' 'miss'
        $null = Wait-HudTitles @($driver) @('Team 1 \| HP 100$') 3
        $pending = 'Team 2 \| HP 0 \| Waiting for spawn$'
        $null = Wait-HudTitles @($target) @($pending) 5
        Save-HudFrame $target (Join-Path $logs 'blocked.png') $pending 'blocked'
        Complete-HudSession @($driver, $target)
    }
