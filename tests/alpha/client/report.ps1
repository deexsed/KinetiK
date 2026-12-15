#Requires -Version 7.3
param([Parameter(Mandatory)] [string] $Directory)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../../network/child-process.ps1')
$setup = Get-Content -LiteralPath "$Directory/setup.json" -Raw -Encoding utf8 | ConvertFrom-Json
$record = Get-Content -LiteralPath "$Directory/result.json" -Raw -Encoding utf8 | ConvertFrom-Json
$view = Read-NetworkLog "$Directory/sandbox.out"
$server = Read-NetworkLog "$Directory/server.out"
if ($record.players.Count -ne 16 -or ($record.scores | Measure-Object -Sum).Sum -le 0 -or
    $record.mapId -cne $setup.Map.mapId -or
    $record.revision -cne $setup.Map.revision -or $record.endReason -cne 'timeLimit' -or
    !$server.Contains("match_id=$($record.matchId)") -or
    !$server.Contains("match_finished_tick=$($record.finishTick) scores=$($record.scores -join ',') ")) {
    throw 'Wrong map, result, roster or match identity'
}
foreach ($seat in 1..15) {
    $log = Read-NetworkLog "$Directory/seat-$seat.log"
    if ($log -cnotmatch "(?m)^seat=$seat frames=[1-9][0-9]* broken=8 distance=") {
        throw "Missing driver completion for seat $seat"
    }
}
$start = Get-SessionCoordinate $server 'match_started_tick' 'server'
$network = [regex]::Matches($server,'(?m)^tick=(\d+) peers=(\d+) ')
$reports = 0
foreach ($sample in $network) {
    $tick = [long]$sample.Groups[1].Value - $start
    if ($tick -ge 3600 -and $tick -lt 21600) {
        if ($sample.Groups[2].Value -cne '16') { throw "Lost a participant at tick $tick" }
        ++$reports
    }
}
if ($reports -lt 2) { throw 'Missing server connection diagnostics' }
$events = [regex]::Matches($server,'(?m)^sample=(\d+) .* end_ns=(\d+) .* segments=([1-9]\d*)\s*$')
$segments = 0
foreach ($event in $events) { $segments += [int]$event.Groups[3].Value }
if ($segments -ne 8) { throw 'Expected eight destroyed segments' }
$first = [long]$events[0].Groups[1].Value - $start
$last = [long]$events[-1].Groups[1].Value - $start
$ns = [long]$events[-1].Groups[2].Value - [long]$events[0].Groups[2].Value
if ($first -lt 3600 -or $last -gt 21600 -or $last-$first -gt 60 -or $ns -gt 1e9) {
    throw 'Gate burst missed the measurement window or exceeded one second'
}
foreach ($expected in 'benchmark_started=1','network_frame_ready=1','render_extent=1920x1080',
                     'swapchain=1920x1080 ','validation=disabled','hidden_segments=8',
                     "map=$($record.mapId) revision=$($record.revision)") {
    if (!$view.Contains($expected)) { throw "Sandbox did not report $expected" }
}
if ($view -cmatch '(?m)^(?:swapchain|render_extent)=(?!1920x1080\b)') {
    throw 'Client resolution changed during the benchmark'
}
$elapsed = Get-SessionCoordinate $view 'benchmark_elapsed_ms' 'sandbox'
if ($elapsed -lt 300000) { throw 'Incomplete measurement' }
$summary = [ordered]@{
    Setup = $setup
    PeerSamples = $reports
    FirstBreakTick = $first
    LastBreakTick = $last
    BurstMs = $ns / 1e6
    Score = $record.scores
    ElapsedMs = $elapsed
}
if ($view -cnotmatch '(?m)^gpu=(.+) api=(\S+) driver_raw=(\d+) ') { throw 'Missing graphics adapter' }
$summary.Gpu = $Matches[1]
$summary.Api = $Matches[2]
$summary.Driver = $Matches[3]
if ($view -cnotmatch '(?m)^swapchain=1920x1080 .+ present=(\S+) samples=(\d+)') { throw 'Missing swapchain' }
$summary.PresentMode = $Matches[1]
$summary.Samples = [int]$Matches[2]
foreach ($field in 'frames_over_budget','draw_calls_per_frame','triangles_per_frame','scene_memory_bytes','peak_debris_triangles') {
    $summary[$field] = Get-SessionCoordinate $view $field 'sandbox'
}
if ($summary.peak_debris_triangles -notin (1..192)) { throw 'Invalid Low debris count' }
if ($view -cnotmatch '(?m)^frame_ms n=([1-9]\d*) ') { throw 'Missing frame samples' }
$count = [int]$Matches[1]
if ($summary.frames_over_budget -ne [regex]::Matches($view,'(?m)^slow_frame=').Count) {
    throw 'Slow-frame diagnostics are incomplete'
}
$summary.MeasuredFrames = $count
$summary.Fps = $count * 1000 / $elapsed
$summary.OverPercent = $summary.frames_over_budget * 100 / $count
foreach ($metric in 'frame','prepare','acquire','cpu_record_submit','present','fence_wait','readback','gpu') {
    if ($view -cnotmatch "(?m)^${metric}_ms n=$count p50=([0-9.e+-]+) p95=([0-9.e+-]+) p99=([0-9.e+-]+)") {
        throw "Missing samples for $metric"
    }
    $summary["${metric}_ms"] = [ordered]@{p50=[double]$Matches[1]; p95=[double]$Matches[2]; p99=[double]$Matches[3]}
}
$summary.FrameBudgetMet = $summary.frame_ms.p95 -le 16.67
$summary | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath "$Directory/summary.json" -Encoding utf8NoBOM
Write-Host "Frames $count, p95 $($summary.frame_ms.p95) ms, p99 $($summary.frame_ms.p99) ms"
