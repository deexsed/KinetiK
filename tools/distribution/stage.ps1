#Requires -Version 7.3
param(
    [Parameter(Mandatory)] [string] $BuildDirectory,
    [Parameter(Mandatory)] [string] $Installer,
    [Parameter(Mandatory)] [string] $Maps,
    [Parameter(Mandatory)] [ValidateLength(1,2048)] [string] $Origin,
    [Parameter(Mandatory)] [string] $Certificate,
    [Parameter(Mandatory)] [string] $Destination
)
$ErrorActionPreference = 'Stop'
$build = [IO.Path]::TrimEndingDirectorySeparator((Resolve-Path -LiteralPath $BuildDirectory).Path)
$mapsRoot = [IO.Path]::TrimEndingDirectorySeparator((Resolve-Path -LiteralPath $Maps).Path)
$installerPath = (Resolve-Path -LiteralPath $Installer).Path
$inventory = @(& $installerPath layout)
if ($LASTEXITCODE -or !$inventory.Count) { throw 'Cannot read public layout' }

$address = [uri]::new($Origin, [UriKind]::Absolute)
if ($Origin -cnotmatch '\Ahttps://[^\\/?#@%\s]+\z' -or !$address.IsWellFormedOriginalString() -or
    !$address.Host -or !$address.Port -or $address.UserInfo) {
    throw 'Expected an HTTPS origin without credentials, path, query or fragment'
}
if ($address.HostNameType -eq [UriHostNameType]::Dns) {
    $port = if ($address.IsDefaultPort) { '' } else { ":$($address.Port)" }
    $Origin = "https://$($address.IdnHost)$port"
}
if ($Origin.Length -gt 2048 -or $Origin -cmatch '[^\x21-\x7e]') { throw 'Invalid encoded HTTPS origin' }
. "$PSScriptRoot/staging.ps1"
$publicCertificate = Read-ApiCertificate $Certificate

$target = [IO.Path]::TrimEndingDirectorySeparator($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination))
if (Test-Path -LiteralPath $target) { throw 'Use a new public client directory' }
Invoke-ClientStage ([IO.Path]::GetDirectoryName($target)) $inventory {
    param($stage)
    foreach ($name in $inventory) {
        $file = Join-Path $stage $name
        $null = [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($file))
        if ($name -ceq 'ca.pem') {
            [IO.File]::WriteAllText($file, $publicCertificate)
        } elseif ($name -ceq 'service.json') {
            [IO.File]::WriteAllText($file, (@{ origin = $Origin } | ConvertTo-Json -Compress))
        } else {
            $inputRoot, $relative = if ($name -ceq 'KinetiK.exe') { $build, 'apps/game/KinetiK.exe' }
                elseif ($name.StartsWith('maps/', [StringComparison]::Ordinal)) { $mapsRoot, $name.Substring(5) }
                elseif ($name.StartsWith('phase1-client/', [StringComparison]::Ordinal)) { $build, $name }
                else { throw 'Unknown client asset' }
            $source = ''
            foreach ($component in @($inputRoot) + $relative.Split('/')) {
                $source = [IO.Path]::Combine($source, $component)
                if ([IO.File]::GetAttributes($source) -band [IO.FileAttributes]::ReparsePoint) { throw 'Linked client input' }
            }
            [IO.File]::Copy($source, $file)
        }
    }
    $null = Get-VerifiedClientProtocol $build $stage
    [IO.Directory]::Move($stage, $target)
}
Write-Host "Public payload staged in $target"
