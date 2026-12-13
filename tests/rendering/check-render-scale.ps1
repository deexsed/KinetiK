#Requires -Version 7.3
param([Parameter(Mandatory)][string] $BuildDirectory)

$ErrorActionPreference = 'Stop'
$sandbox = Join-Path $BuildDirectory 'apps/sandbox/kinetik-sandbox-vulkan.exe'
$previousSync = $env:VK_LAYER_VALIDATE_SYNC
try {
    $env:VK_LAYER_VALIDATE_SYNC = '1'
    $report = & $sandbox 110 --exercise --size 961x541 --render-scale 75
    if ($LASTEXITCODE) { throw "Render-scale scenario failed with $LASTEXITCODE" }
    foreach ($line in 'render_extent=721x406', 'render_extent=540x315', 'window_recreated=1 frames=60') {
        if ($report -cnotcontains $line) { throw "Missing $line" }
    }
    if (@($report -ceq 'validation_errors=0').Count -ne 2) {
        throw 'Expected successful Vulkan validation on both window lifetimes'
    }
    foreach ($value in '0', '49', '101', '80.5', '75%') {
        $message = & $sandbox 1 --render-scale $value 2>&1
        if (!$LASTEXITCODE -or "$message" -notmatch 'Usage:') { throw "Invalid scale accepted or wrong error for $value" }
    }
} finally {
    $env:VK_LAYER_VALIDATE_SYNC = $previousSync
}
