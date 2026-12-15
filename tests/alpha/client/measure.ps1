#Requires -Version 7.3
param(
    [string] $BuildDirectory = 'builds/phase14-view',
    [string] $LinuxDirectory = 'builds/phase14-load',
    [string] $MapDirectory = 'temp/phase14/maps/depot',
    [string] $Image = 'kinetik-phase1-toolchain:ram',
    [ValidateRange(1024,65535)] [int] $Port = 29157,
    [ValidatePattern('^\d+-\d+$')] [string] $CpuSet
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../../vehicle/fleet-session.ps1')
$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
$linux = (Resolve-Path -LiteralPath $LinuxDirectory).Path
$package = (Resolve-Path -LiteralPath $MapDirectory).Path
$metadata = Get-Content "$package/map.json" -Raw -Encoding utf8 | ConvertFrom-Json
if ($metadata.id -cne 'depot' -or $metadata.players -ne 16 -or $metadata.segments -ne 8) {
    throw 'Expected the 16-player depot'
}
$parts = @(Get-FleetParts $package)
$executable = (Resolve-Path -LiteralPath "$build/apps/sandbox/kinetik-sandbox-vulkan.exe").Path
$docker = (Get-Command docker.exe -CommandType Application | Select-Object -First 1).Source
$imageHash = & $docker image inspect --format '{{.Id}}' -- $Image
if ($LASTEXITCODE -or $imageHash -cnotmatch '^sha256:[0-9a-f]{64}$') { throw 'No local toolchain image' }
$name = "kinetik-view-$([guid]::NewGuid().ToString('N'))"
$logs = (New-Item -ItemType Directory -Path "$PSScriptRoot/../../../temp/phase14/client/$name").FullName
Write-Host "Client benchmark in $logs"
$details = [ordered]@{
    ClientSha256 = (Get-FileHash $executable).Hash
    ServerSha256 = (Get-FileHash "$linux/kinetik-game-server").Hash
    DriverSha256 = (Get-FileHash "$linux/kinetik-load-client").Hash
    ClientArchiveSha256 = (Get-FileHash "$package/windows-client.kpak").Hash
    ServerArchiveSha256 = (Get-FileHash "$package/linux-server.kpak").Hash
    LinuxImage = $imageHash
    LinuxCpuSet = $CpuSet
    OS = [Runtime.InteropServices.RuntimeInformation]::OSDescription
    CPU = (Get-CimInstance Win32_Processor).Name.Trim()
    InstalledBytes = (Get-CimInstance Win32_PhysicalMemory | Measure-Object Capacity -Sum).Sum
    Map = $metadata
}
$children = [Collections.Generic.List[object]]::new()
$container = $null
$localServer = $null
try {
    # Existing project containers have no published UDP port. Publish on loopback only.
    $run = @('run','--rm','--name',$name,'--init','--read-only','--cap-drop','ALL',
        '--security-opt','no-new-privileges','--publish',"127.0.0.1:${Port}:29999/udp",
        '--mount',"type=bind,source=$linux,target=/bin-load,readonly",
        '--mount',"type=bind,source=$package,target=/map,readonly",
        '--mount',"type=bind,source=$PSScriptRoot,target=/scripts,readonly",
        '--mount',"type=bind,source=$logs,target=/run-data",
        '--workdir','/run-data')
    if ($CpuSet) { $run += "--cpuset-cpus=$CpuSet" }
    $run += @($imageHash,'bash','/scripts/depot.sh')
    $container = Start-SessionChild 'server' $docker $run
    Wait-SessionStage $container 25 'listening_udp='
    $localServer = $container
    $arguments = @('--map',"$package/windows-client.kpak",'--resources',"$build/phase1-client",
        '--connect',"127.0.0.1:$Port",'--lineup',"$package/lineup.json",'--vehicle','16',
        '--quality','low','--size','1920x1080','--no-validation','--benchmark-match') + $parts
    $view = Start-SessionChild 'sandbox' $executable $arguments
    Wait-SessionStage $view 45 'network_frame_ready=1'
    $null = New-Item -ItemType File -Path "$logs/drivers"
    Wait-SessionStage $view 85 'benchmark_started=1'
    $null = New-Item -ItemType File -Path "$logs/start"
    Write-Host 'Warm-up complete, measuring 300 s'
    $peak = $gpuPeak = $samples = 0
    $timer = [Diagnostics.Stopwatch]::StartNew()
    while (!$view.Process.WaitForExit(5000)) {
        if ($timer.Elapsed.TotalSeconds -gt 320 -or $container.Process.HasExited) {
            throw 'Timeout or server failure during frame capture'
        }
        $view.Process.Refresh()
        if ($view.Process.HasExited) { break }
        $peak = [Math]::Max([long]$peak, $view.Process.PeakWorkingSet64)
        $gpu = Get-CimInstance Win32_PerfFormattedData_GPUPerformanceCounters_GPUProcessMemory `
            -Property Name,DedicatedUsage -OperationTimeoutSec 4 -ErrorAction SilentlyContinue |
            Where-Object Name -Like "pid_$($view.Process.Id)_*" | Measure-Object DedicatedUsage -Sum
        if ($gpu.Sum) {
            $gpuPeak = [Math]::Max([long]$gpuPeak, [long]$gpu.Sum)
            ++$samples
        }
    }
    if ($view.Process.ExitCode) { throw "Sandbox failed with exit code $($view.Process.ExitCode)" }
    if (!$view.CopyOut.Wait(5000) -or !(Read-NetworkLog "$logs/sandbox.out").Contains('benchmark_elapsed_ms=')) {
        throw 'Sandbox closed before the five-minute measurement completed'
    }
    $null = New-Item -ItemType File -Path "$logs/stop"
    $localServer = $null
    Wait-SessionStage $container 30
} finally {
    if ($container -and !$container.Process.HasExited) { & $docker stop --time 2 $name | Out-Null }
    foreach ($child in $children) { Close-NetworkChild $child }
}
$details.PeakWorkingSet = $peak
$details.SampledDedicatedBytes = $gpuPeak
$details.GpuMemorySamples = $samples
$details | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath "$logs/setup.json" -Encoding utf8NoBOM
& "$PSScriptRoot/report.ps1" -Directory $logs
