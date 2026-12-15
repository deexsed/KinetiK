#Requires -Version 7.3
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Payload,
    [Parameter(Mandatory)] [string] $Feed,
    [Parameter(Mandatory)] [string] $PrivateKey,
    [Parameter(Mandatory)] [string] $Installer,
    [Parameter(Mandatory)] [ValidateSet('stable','beta','dev', IgnoreCase=$false)] [string] $Channel,
    [Parameter(Mandatory)] [ValidateLength(1,64)] [string] $Version,
    [Parameter(Mandatory)] [ValidateRange(1, [long]::MaxValue)] [long] $Generation,
    [ValidateRange(1, 2147483647)] [int] $Protocol = 7
)
$ErrorActionPreference = 'Stop'
if (!$IsWindows) { throw 'The public client is published on Windows' }
if ($Version -cnotmatch '\A[0-9]+\.[0-9]+\.[0-9]+(?:-[A-Za-z0-9.-]+)?\z') { throw 'Invalid release version' }
if ($Channel -eq 'stable' -and $Version.Contains('-')) { throw 'Use a preview channel for prereleases' }
$client = (Resolve-Path -LiteralPath $Payload).Path
$installerPath = (Resolve-Path -LiteralPath $Installer).Path
$keyPath = (Resolve-Path -LiteralPath $PrivateKey).Path
$mirror = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Feed)
foreach ($dir in $client, $mirror) {
    $relative = [IO.Path]::GetRelativePath($dir, $keyPath)
    if (!$relative.StartsWith('..\') -and ![IO.Path]::IsPathRooted($relative)) {
        throw 'Keep signing keys outside the client and public feed'
    }
}
$inventory = @(& $installerPath layout)
if ($LASTEXITCODE -or !$inventory.Count) { throw 'Cannot read public layout' }

# Enumerate only the restricted tree. Refuse links and unexpected entries
# before copying bytes or opening the private key.
function Test-ClientTree([string] $Folder) {
    if ([IO.File]::GetAttributes($Folder) -band [IO.FileAttributes]::ReparsePoint) { throw 'Linked directory' }
    foreach ($entry in [IO.Directory]::EnumerateFileSystemEntries($Folder)) {
        $attributes = [IO.File]::GetAttributes($entry)
        if ($attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Linked file in client' }
        $relative = [IO.Path]::GetRelativePath($client, $entry).Replace('\','/')
        if ($attributes -band [IO.FileAttributes]::Directory) {
            if (!($inventory.Where({ $_.StartsWith("$relative/", [StringComparison]::Ordinal) }, 'First'))) {
                throw 'Directory outside public inventory'
            }
            Test-ClientTree $entry
        } elseif ($inventory -cnotcontains $relative) {
            throw 'File outside public inventory'
        }
    }
}
Test-ClientTree $client

# Verify the exact signed bytes with the shipped validator before making
# any new release objects visible to the public.
$stage = Join-Path $PSScriptRoot "../../temp/phase14/distribution/seal-$([guid]::NewGuid().ToString('N'))"
$null = [IO.Directory]::CreateDirectory($stage)
$records = [Collections.Generic.List[string]]::new()
$copies = [Collections.Generic.List[object]]::new()
$objectRoot = Join-Path $mirror 'objects'
foreach ($name in $inventory) {
    $inputPath = Join-Path $client $name
    $dest = Join-Path $stage $name
    $length = [IO.FileInfo]::new($inputPath).Length
    $limit = if ($name.EndsWith('.kpak')) { 4GB } elseif ($name.EndsWith('.exe')) { 256MB } else { 16MB }
    if (!$length -or $length -gt $limit) { throw "Invalid client size for $name" }
    $null = [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest))
    [IO.File]::Copy($inputPath, $dest)
    $hash = (Get-FileHash -LiteralPath $dest -Algorithm SHA256).Hash.ToLowerInvariant()
    $records.Add("$hash $length $name")
    $copies.Add(@{ blob = Join-Path $objectRoot $hash; file = $dest; hash = $hash })
}
$lines = @('KinetiK/1', $Channel, "$Generation", $Version, "$Protocol") + $records.ToArray()
$body = [string]::Join([char]10, $lines) + [char]10
$rsa = [Security.Cryptography.RSA]::Create()
try {
    $rsa.ImportFromPem([IO.File]::ReadAllText($keyPath))
    if ($rsa.KeySize -ne 3072) { throw 'Expected a 3072-bit RSA key' }
    $signature = $rsa.SignData([Text.Encoding]::ASCII.GetBytes($body),
        [Security.Cryptography.HashAlgorithmName]::SHA256, [Security.Cryptography.RSASignaturePadding]::Pss)
} finally { $rsa.Dispose() }
$envelope = [Convert]::ToHexString($signature).ToLowerInvariant() + [char]10 + $body
$receipt = Join-Path $stage 'release.krel'
[IO.File]::WriteAllText($receipt, $envelope, [Text.Encoding]::ASCII)
& $installerPath audit $stage
if ($LASTEXITCODE) { throw 'Release not signed by the pinned publisher or public audit failed' }

$null = [IO.Directory]::CreateDirectory($objectRoot)
foreach ($path in $mirror, $objectRoot) {
    if ([IO.File]::GetAttributes($path) -band [IO.FileAttributes]::ReparsePoint) { throw 'Linked feed directory' }
}
function Publish-File([string] $File, [string] $Target) {
    $pending = "$Target.$([guid]::NewGuid().ToString('N')).tmp"
    [IO.File]::Copy($File, $pending)
    [IO.File]::Move($pending, $Target, $true)
}
foreach ($copy in $copies) {
    if ([IO.File]::Exists($copy.blob)) {
        if ([IO.File]::GetAttributes($copy.blob) -band [IO.FileAttributes]::ReparsePoint) { throw 'Linked object' }
        if ((Get-FileHash -LiteralPath $copy.blob -Algorithm SHA256).Hash -eq $copy.hash) { continue }
    }
    Publish-File $copy.file $copy.blob
}
Publish-File $receipt (Join-Path $mirror "$Channel.krel")
# Remove only the files created for this successful publication.
foreach ($copy in $copies) { [IO.File]::Delete($copy.file) }
[IO.File]::Delete($receipt)
$createdFolders = $copies | ForEach-Object { [IO.Path]::GetDirectoryName($_.file) } | Sort-Object -Unique -Descending
foreach ($folder in $createdFolders) {
    $current = $folder
    while ($current -ne $stage -and [IO.Directory]::Exists($current) -and
           ![IO.Directory]::EnumerateFileSystemEntries($current).GetEnumerator().MoveNext()) {
        [IO.Directory]::Delete($current)
        $current = [IO.Path]::GetDirectoryName($current)
    }
}
[IO.Directory]::Delete($stage)
