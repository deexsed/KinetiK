$apiCertificateLimit = 64KB

function Get-VerifiedClientProtocol([string] $BuildDirectory, [string] $Stage) {
    $checker = Join-Path $BuildDirectory 'apps/game/kinetik-check-client.exe'
    if (!(Test-Path -LiteralPath $checker -PathType Leaf)) { throw 'Build kinetik-check-client first' }
    $built = Get-FileHash -LiteralPath (Join-Path $BuildDirectory 'apps/game/KinetiK.exe')
    $staged = Get-FileHash -LiteralPath (Join-Path $Stage 'KinetiK.exe')
    if ($built.Hash -cne $staged.Hash) { throw 'Client executable does not match the trusted build' }
    $output = & $checker $Stage 2>&1
    if ($LASTEXITCODE) { throw "Client validation failed: $output" }
    if ($output -isnot [string] -or $output -cnotmatch '\A[1-9][0-9]{0,2}\z') { throw 'Invalid client protocol' }
    return [byte]$output
}

function Read-ApiCertificate([string] $Path) {
    $cert = Get-Item -LiteralPath $Path
    if ($cert.PSIsContainer -or $cert.Length -gt $apiCertificateLimit -or
        $cert.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'Expected a public CA certificate file'
    }
    # Validate the bytes consumed by the TLS client without BOM-based transcoding.
    $pem = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($cert.FullName))
    if ($pem -cnotmatch '\A\s*-----BEGIN CERTIFICATE-----([A-Za-z0-9+/\s=]+)-----END CERTIFICATE-----\s*\z') {
        throw 'Provide exactly one public CA certificate without any private material'
    }
    $encoded = $Matches[1] -replace '\s', ''
    $ca = [Security.Cryptography.X509Certificates.X509Certificate2]::CreateFromPem($pem)
    try {
        if ($encoded -cne [Convert]::ToBase64String($ca.RawData)) { throw 'Unexpected certificate data' }
        $now = [DateTime]::Now
        if ($now -lt $ca.NotBefore -or $now -gt $ca.NotAfter) { throw 'API CA certificate is outside its validity period' }
        return $ca.ExportCertificatePem()
    } finally { $ca.Dispose() }
}

# The caller owns the parent directory. Leave any unexpected files alone.
function Invoke-ClientStage([string] $Parent, [string[]] $Files, [scriptblock] $Action) {
    $parentPath = [IO.Path]::GetFullPath($Parent)
    $null = [IO.Directory]::CreateDirectory($parentPath)
    $stage = Join-Path $parentPath "stage-$([guid]::NewGuid().ToString('N')).tmp"
    foreach ($name in $Files) {
        if ($name -cnotmatch '\A[A-Za-z0-9_-][A-Za-z0-9._-]*(/[A-Za-z0-9_-][A-Za-z0-9._-]*)*\z') {
            throw 'Invalid client inventory path'
        }
    }
    $null = New-Item -ItemType Directory -Path $stage -ErrorAction Stop
    try {
        & $Action $stage
    } finally {
        # A successful directory rename transfers ownership to the caller.
        if ([IO.Directory]::Exists($stage)) {
            $folders = [Collections.Generic.HashSet[string]]::new()
            foreach ($name in $Files) {
                $file = Join-Path $stage $name
                if ([IO.File]::Exists($file)) { [IO.File]::Delete($file) }
                $folder = [IO.Path]::GetDirectoryName($file)
                while ($folder -ne $stage -and $folders.Add($folder)) {
                    $folder = [IO.Path]::GetDirectoryName($folder)
                }
            }
            foreach ($folder in ($folders | Sort-Object -Descending)) {
                if ([IO.Directory]::Exists($folder)) { [IO.Directory]::Delete($folder) }
            }
            [IO.Directory]::Delete($stage)
        }
    }
}
