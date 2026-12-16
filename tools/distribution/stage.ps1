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
$cert = Get-Item -LiteralPath $Certificate
if ($cert.Length -gt 64KB -or $cert.Attributes -band [IO.FileAttributes]::ReparsePoint) {
    throw 'Expected a public CA certificate file'
}
$inputCertificate = [IO.File]::ReadAllText($cert.FullName)
if ($inputCertificate -cnotmatch '\A\s*-----BEGIN CERTIFICATE-----[A-Za-z0-9+/\s=]+-----END CERTIFICATE-----\s*\z') {
    throw 'Provide exactly one public CA certificate without any private material'
}
$ca = [Security.Cryptography.X509Certificates.X509Certificate2]::CreateFromPem($inputCertificate)
try {
    $now = [DateTime]::Now
    if ($now -lt $ca.NotBefore -or $now -gt $ca.NotAfter) { throw 'API CA certificate is outside its validity period' }
    $publicCertificate = $ca.ExportCertificatePem()
} finally { $ca.Dispose() }

$target = [IO.Path]::TrimEndingDirectorySeparator($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination))
if (Test-Path -LiteralPath $target) { throw 'Use a new public client directory' }
. "$PSScriptRoot/staging.ps1"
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
    [IO.Directory]::Move($stage, $target)
}
Write-Host "Public payload staged in $target"
