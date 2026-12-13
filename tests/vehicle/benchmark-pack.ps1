#Requires -Version 7.3
# Package a trusted local Release build and a Forge fixture for an offline Windows run.
param(
    [string] $BuildDirectory = 'builds/phase10-client',
    [ValidatePattern('^[A-Za-z0-9_-]{1,64}$')] [string] $Name = 'fleet'
)
$ErrorActionPreference = 'Stop'
$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
$root = (Resolve-Path -LiteralPath "$PSScriptRoot/../..").Path
$package = "$root/temp/phase10/benchmark/$Name/package"
$cache = Get-Content -LiteralPath "$build/CMakeCache.txt" -Raw
if ($cache -cnotmatch '(?m)^CMAKE_BUILD_TYPE:STRING=Release\s*$') { throw 'Expected a Release build' }

# Keep the normal runner layout and its defaults on the receiving PC.
$files = [ordered]@{}
foreach ($exe in 'apps/server/kinetik-game-server.exe', 'engine/network/kinetik-benchmark-client.exe',
                  'apps/sandbox/kinetik-sandbox-vulkan.exe') {
    $files["builds/phase10-client/$exe"] = "$build/$exe"
}
foreach ($script in 'tests/network/child-process.ps1', 'tests/vehicle/benchmark.ps1') {
    $files[$script] = "$root/$script"
}
foreach ($file in 'windows-client.kpak', 'linux-server.kpak', 'windows-client/manifest.kmap', 'vehicle-parts.txt') {
    $files["temp/phase10/benchmark/fleet/package/$file"] = "$package/$file"
}

# Use the resource list shipped by Forge, excluding the unrelated collision demo.
$resources = [IO.Compression.ZipFile]::OpenRead("$build/phase1-bundles/windows-client.zip")
try {
    foreach ($entry in $resources.Entries) {
        if ($entry.FullName -in 'manifest.txt', 'barrier.kcol') { continue }
        if ($entry.FullName -cnotmatch '^[a-z0-9.-]+\.(spv|kmat|kmesh|ktx2)$') { throw 'Unexpected resource name' }
        $files.Add("builds/phase10-client/phase1-client/$($entry.Name)", "$build/phase1-client/$($entry.Name)")
    }
} finally { $resources.Dispose() }

$output = "$build/kinetik-benchmark-$Name.zip"
$temporary = "$output.$([guid]::NewGuid().ToString('N')).tmp"
try {
    $archive = [IO.Compression.ZipFile]::Open($temporary, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($file in $files.GetEnumerator()) {
            $source = Get-Item -LiteralPath $file.Value
            if ($source.LinkType -or $source.PSIsContainer -or !$source.Length) { throw "Invalid input $($file.Key)" }
            $null = [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $source.FullName, $file.Key)
        }
    } finally { $archive.Dispose() }
    [IO.File]::Move($temporary, $output, $true)
} finally { [IO.File]::Delete($temporary) }
Get-FileHash -LiteralPath $output -Algorithm SHA256
