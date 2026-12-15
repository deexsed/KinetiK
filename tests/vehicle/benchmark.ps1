#Requires -Version 7.3
# Phase 10 client smoke benchmark: 30 warm-up frames. The Phase 14
# five-minute acceptance run and server tick percentiles are separate measurements.
param(
    [string] $BuildDirectory = 'builds/phase10-client',
    [ValidatePattern('^[A-Za-z0-9_-]{1,64}$')] [string] $Name = 'fleet',
    [ValidateRange(1024, 65535)] [int] $Port = 28982,
    [ValidateRange(600, 4096)] [int] $TimedFrames = 1200,
    [switch] $Build,
    [switch] $Performance,
    [switch] $Headless
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../network/child-process.ps1')

$root = Join-Path $PSScriptRoot "../../temp/phase10/benchmark/$Name"
$package = Join-Path $root 'package'
if ($Performance -and $Headless) { throw 'Performance mode requires the graphical client' }
# A runner may use binaries from an exported tree or another checkout.
# Only attribute a revision when this invocation builds a stable clean tree.
$buildRevision = $null
if ($Build) {
    $repository = (Resolve-Path -LiteralPath "$PSScriptRoot/../..").Path
    $cache = Get-Content -LiteralPath "$BuildDirectory/CMakeCache.txt" -Raw
    if ($cache -notmatch '(?m)^CMAKE_HOME_DIRECTORY:INTERNAL=([^\r\n]+)' -or
        (Resolve-Path -LiteralPath $Matches[1]).Path -ne $repository) {
        throw 'Build directory belongs to another source tree'
    }
    function Get-CleanRevision {
        $revision = git -C $repository rev-parse --verify HEAD
        if ($LASTEXITCODE) { throw 'Cannot determine source revision' }
        $changes = git -C $repository status --porcelain --untracked-files=normal
        if ($LASTEXITCODE) { throw 'Cannot inspect source changes' }
        if (!$changes) { return $revision }
    }
    $before = Get-CleanRevision
    $targets = @('kinetik-game-server', 'kinetik-benchmark-client')
    if (!$Headless) { $targets += 'kinetik-sandbox-vulkan' }
    & cmake --build $BuildDirectory --target @targets
    if ($LASTEXITCODE) { throw 'Benchmark build failed' }
    if ($before -and $before -ceq (Get-CleanRevision)) { $buildRevision = $before }
}
if (!$Headless) {
    $cpu = Get-CimInstance Win32_Processor -Property Name | ForEach-Object { $_.Name.Trim() }
    $memory = Get-CimInstance Win32_PhysicalMemory -Property Capacity | Measure-Object -Property Capacity -Sum
    if (!$cpu -or !$memory.Sum) { throw 'Cannot determine benchmark CPU or installed RAM' }
    $hardware = @{ Processor = $cpu -join ', '; InstalledRamBytes = [long]$memory.Sum }
}
$serverOptions = foreach ($seat in 1..16) {
    if ($seat % 2) { '--tracked' } else { '--wheeled' }
    '9d7417d0-9ce3-4793-83be-{0:d12}' -f $seat
}

Invoke-NetworkSession $BuildDirectory $package $root $Port '' $false -ClientFile 'kinetik-benchmark-client.exe' -ServerArchive -ServerOptions $serverOptions -Scenario {
    $summary.Headless = [bool] $Headless
    $summary.ServerSha256 = (Get-FileHash -LiteralPath $server).Hash
    $summary.ServerArchiveSha256 = (Get-FileHash -LiteralPath $serverPackage).Hash
    if ((Read-NetworkLog "$logs/server.out") -cnotmatch '(?m)^map=([0-9a-f-]{36}) revision=([0-9a-f]{64}) ') {
        throw 'Missing server map identity'
    }
    $summary.Map = $Matches[1]
    $summary.Revision = $Matches[2]
    $summary.BuildRequested = [bool] $Build
    $summary.BuildRevision = $buildRevision
    $drivers = foreach ($seat in 1..16) {
        Start-SessionChild "seat-$seat" $client @($clientPackage, $endpoint, [string] $seat, $logs)
    }
    Wait-SessionStage $drivers 30 ' ready=1 '
    $summary.ReadyDrivers = $drivers.Count

    if (!$Headless) {
        $sandbox = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'apps/sandbox/kinetik-sandbox-vulkan.exe')).Path
        $summary.SandboxSha256 = (Get-FileHash -LiteralPath $sandbox).Hash
        $summary.Quality = 'low'
        $summary.Resolution = '1920x1080'
        $summary.Hardware = $hardware
        $partsFile = Get-Item -LiteralPath (Join-Path $package 'vehicle-parts.txt')
        if ($partsFile.LinkType -or $partsFile.PSIsContainer -or $partsFile.Length -gt 32KB) {
            throw 'Expected a regular vehicle part manifest'
        }
        $archive = (Resolve-Path -LiteralPath "$package/windows-client.kpak").Path
        $summary.ClientArchiveSha256 = (Get-FileHash -LiteralPath $archive).Hash
        $hardware.OS = [Runtime.InteropServices.RuntimeInformation]::OSDescription
        $summary.TimedFrames = $TimedFrames
        $totalFrames = 30 + $TimedFrames
        $arguments = @([string]$totalFrames, '--quality', 'low', '--size', '1920x1080', '--map', $archive, '--connect', $endpoint)
        $resources = (Resolve-Path -LiteralPath "$BuildDirectory/phase1-client").Path
        $arguments += @('--resources', $resources)
        if ($Performance) { $arguments += '--no-validation' }
        $parts = Get-Content -LiteralPath $partsFile.FullName
        if ($parts.Count -ne 160) { throw 'Expected 160 vehicle part bindings' }
        foreach ($line in $parts) {
            if ($line -cnotmatch '^[0-9a-f-]{36}:[0-9a-f-]{36}:[a-z-]+$') { throw 'Invalid part binding' }
            $arguments += @('--part', $line)
        }
        $view = Start-SessionChild 'sandbox' $sandbox $arguments
        Wait-SessionStage $view 40 'warmup_complete=1'
        if (!(Read-NetworkLog "$logs/sandbox.out").Contains('network_frame_ready=1')) {
            throw 'Sandbox did not present the network scene'
        }
    }

    $null = New-Item -ItemType File -Path "$logs/start"
    Wait-SessionStage $drivers 12 'moved=1 destroyed=8 '
    Wait-SessionStage $drivers 10 ' slalom=1 '
    $summary.SlalomDrivers = $drivers.Count
    $summary.LastSlalomTick = 0L
    foreach ($driver in $drivers) {
        $output = Read-NetworkLog "$logs/$($driver.Role).out"
        if ($output -cnotmatch ' slalom=1 tick=([0-9]+)') { throw "Missing slalom tick for $($driver.Role)" }
        $summary.LastSlalomTick = [Math]::Max($summary.LastSlalomTick, [long]$Matches[1])
    }
    if (!$Headless) {
        Wait-SessionStage $view 120
        if (!$view.CopyOut.Wait(5000)) { throw 'Sandbox output did not drain' }
        $report = Read-NetworkLog "$logs/sandbox.out"
        if ($report -cnotmatch '(?m)^tick=([0-9]+) .* visible_colliders=') { throw 'Missing final Sandbox tick' }
        $summary.LastSandboxTick = [long]$Matches[1]
        if ($summary.LastSandboxTick -lt $summary.LastSlalomTick) {
            throw 'Sandbox recording ended before the final driver straightened. Increase -TimedFrames.'
        }
        if (($report -split '\r?\n') -cnotcontains "map=$($summary.Map) revision=$($summary.Revision)") {
            throw 'Sandbox and server map revisions differ'
        }
        foreach ($field in 'scene_memory_bytes','scene_allocations','scene_textures','scene_texture_bytes',
                           'rendered_meshes','rendered_instances','draw_calls_per_frame','triangles_per_frame') {
            if ($report -cnotmatch "(?m)(?:^| )$field=([1-9]\d*)\b") {
                throw "Expected a textured scene with nonzero $field"
            }
            $summary[$field] = [long]$Matches[1]
        }
        if ($report -cnotmatch '(?m)^gpu=(.+?) api=([0-9.]+) driver_raw=(\d+) ') {
            throw 'Missing Vulkan device information'
        }
        $hardware.GraphicsDevice = $Matches[1]
        $hardware.VulkanApi = $Matches[2]
        $hardware.DriverRaw = [uint32]$Matches[3]
        if ($report -cnotmatch '(?m)^swapchain=1920x1080 .+ present=(\S+) samples=(\d+)\s*$') {
            throw 'Missing presentation mode or sample count'
        }
        $summary.PresentMode = $Matches[1]
        $summary.Samples = [int]$Matches[2]
        $validationMarker = if ($Performance) { 'validation=disabled' } else { 'validation_errors=0' }
        if (($report -split '\r?\n') -cnotcontains $validationMarker) { throw 'Unexpected Vulkan validation result' }
        $summary.ValidationEnabled = !$Performance
        foreach ($expected in 'swapchain=1920x1080 ', 'render_extent=1920x1080', "frames=$totalFrames ", 'hidden_segments=8') {
            if (!$report.Contains($expected)) { throw "Missing $expected in Sandbox output" }
        }
        if ($report -cnotmatch '(?m)^peak_debris_triangles=([1-9]\d*)\s*$') { throw 'No debris submitted' }
        $summary.PeakDebrisTriangles = [int]$Matches[1]
        if ($summary.PeakDebrisTriangles -gt 32 * 6) { throw 'Low debris budget exceeded' }
        if ($report -cnotmatch '(?m)^frames_over_budget=(\d+)\s*$') { throw 'Missing slow frame count' }
        $summary.FramesOverBudget = [int]$Matches[1]
        $slowFrames = [regex]::Matches($report, '(?m)^slow_frame=\d+ ')
        if ($summary.FramesOverBudget -gt $TimedFrames -or $slowFrames.Count -ne $summary.FramesOverBudget) {
            throw 'Inconsistent slow frame diagnostics'
        }
        foreach ($metric in 'frame', 'prepare', 'acquire', 'cpu_record_submit', 'present', 'fence_wait', 'readback', 'gpu') {
            if ($report -notmatch "(?m)^${metric}_ms n=$TimedFrames p50=([0-9.]+) p95=([0-9.]+) p99=([0-9.]+)") {
                throw "Missing $TimedFrames samples for $metric"
            }
            $summary[$metric] = @{p50 = [double]$Matches[1]; p95 = [double]$Matches[2]; p99 = [double]$Matches[3]}
        }
        $summary.FrameBudgetMet = $summary.frame.p95 -le 16.67
    }
    $null = New-Item -ItemType File -Path "$logs/stop"
    Wait-SessionStage $drivers 15
    foreach ($driver in $drivers) { $null = Read-SessionOutput $driver }
    $events = [regex]::Matches((Read-NetworkLog "$logs/server.out"), '(?m)^destruction_tick=(\d+) generation=\d+')
    if (!$events.Count) { throw 'Server did not report destruction' }
    $summary.FirstBreakTick = [long]$events[0].Groups[1].Value
    $summary.LastBreakTick = [long]$events[$events.Count - 1].Groups[1].Value
    if ($summary.LastBreakTick - $summary.FirstBreakTick -gt 60) { throw 'Gate destruction exceeded one second' }
    $summary.Destroyed = 8
}
