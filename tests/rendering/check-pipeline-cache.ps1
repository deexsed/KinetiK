#Requires -Version 7.3
param([Parameter(Mandatory)][string] $BuildDirectory)

$ErrorActionPreference = 'Stop'
$previousSync = $env:VK_LAYER_VALIDATE_SYNC
try {
    $env:VK_LAYER_VALIDATE_SYNC = '1'
    $output = & "$BuildDirectory/apps/sandbox/kinetik-sandbox-vulkan.exe" 120 --exercise
    if ($LASTEXITCODE) { throw "Sandbox failed with code $LASTEXITCODE" }
} finally {
    $env:VK_LAYER_VALIDATE_SYNC = $previousSync
}

$devices = 0
$targets = 0
$validated = 0
foreach ($line in $output) {
    if ($line -cmatch '^swapchain=') { ++$targets }
    if ($line -ceq 'validation_errors=0') { ++$validated }
    if ($line -cmatch '^pipelines_created=(\d+) pipeline_feedback=(\d+) pipeline_cache_hits=(\d+)$') {
        $created = [int]$Matches[1]
        $reported = [int]$Matches[2]
        $hits = [int]$Matches[3]
        # The demo has tone mapping, debug lines, effects and a textured mesh.
        # Driver feedback is optional. A hit must have valid feedback.
        if ($targets -lt 1 -or ($devices -eq 0 -and $targets -lt 2) -or
            $created -ne 4 * $targets -or $hits -gt $reported -or $reported -gt $created) {
            throw "Invalid cache counters for $targets swapchains on device $devices. $line"
        }
        Write-Output "device=$devices swapchains=$targets $line"
        ++$devices
        $targets = 0
    }
}
if ($devices -ne 2 -or $validated -ne 2 -or $targets -ne 0 -or
    $output -cnotcontains 'window_recreated=1 frames=60') {
    throw 'Expected a resize and a fresh cache after recreating the window and device'
}
