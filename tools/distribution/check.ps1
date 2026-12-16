#Requires -Version 7.3
# Test fixtures include deliberately invalid signed input. Never use a production key.
param(
    [Parameter(Mandatory)] [string] $BuildDirectory,
    [Parameter(Mandatory)] [string] $Installer,
    [Parameter(Mandatory)] [string] $TestKey,
    [Parameter(Mandatory)] [string] $Payload
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$exe = (Resolve-Path -LiteralPath $Installer).Path
$key = (Resolve-Path -LiteralPath $TestKey).Path
$root = Join-Path $PSScriptRoot "../../temp/phase14/distribution/Проверка $([guid]::NewGuid().ToString('N'))"
$install = Join-Path $root 'Версии игры'
$mirror = Join-Path $root 'Локальный сервер'
$client = Join-Path $root 'Публичные файлы'
$head = Join-Path $mirror 'beta.krel'
$publish = Join-Path $PSScriptRoot 'publish.ps1'
$null = [IO.Directory]::CreateDirectory($root)
Copy-Item -LiteralPath $Payload -Destination $client -Recurse

function Assert-Check([bool] $Valid, [string] $Failure) {
    if (!$Valid) { throw $Failure }
}
function Invoke-Installer([string[]] $Arguments, [switch] $Reject) {
    $output = @(& $exe @Arguments 2>&1)
    if (($LASTEXITCODE -eq 0) -eq $Reject.IsPresent) {
        throw "Unexpected installer status ($LASTEXITCODE) for $($Arguments[0]): $output"
    }
    return [string]($output | Select-Object -Last 1)
}
function Publish-TestRelease([long] $Generation, [string] $Channel = 'beta') {
    & $publish -BuildDirectory $BuildDirectory -Installer $exe -PrivateKey $key -Payload $client -Feed $mirror -Channel $Channel -Generation $Generation -Version "0.15.$Generation" | Out-Null
}
function Write-SignedFixture([string] $Body, [switch] $Untrusted) {
    $rsa = [Security.Cryptography.RSA]::Create(3072)
    try {
        if (!$Untrusted) { $rsa.ImportFromPem([IO.File]::ReadAllText($key)) }
        $signature = $rsa.SignData([Text.Encoding]::ASCII.GetBytes($Body),
            [Security.Cryptography.HashAlgorithmName]::SHA256, [Security.Cryptography.RSASignaturePadding]::Pss)
        [IO.File]::WriteAllText($head, [Convert]::ToHexString($signature).ToLowerInvariant() + [char]10 + $Body)
    } finally { $rsa.Dispose() }
}

# A failed build must leave the destination free for the next attempt.
$stage = Join-Path $PSScriptRoot 'stage.ps1'
$destination = Join-Path $root 'Новая сборка'
$inputs = @{
    BuildDirectory = $BuildDirectory
    Installer = $exe
    Certificate = "$client/ca.pem"
    Origin = 'https://игра.example:29453'
    Destination = $destination
}
$maps = Join-Path $root 'Карты'
$null = [IO.Directory]::CreateDirectory($maps)
function Assert-StageRejected([string] $Reason) {
    $failure = $null
    try { & $stage @inputs -Maps $maps } catch { $failure = $_.Exception }
    Assert-Check ($failure -and $failure.Message.Contains($Reason)) "Unexpected staging result: $failure"
    Assert-Check (!(Test-Path -LiteralPath $destination)) 'Incomplete client published'
    Assert-Check (!(Get-ChildItem -LiteralPath $root -Filter '*.tmp')) 'Incomplete stage left behind'
}
$expiredPath = Join-Path $root 'expired.pem'
$rsa = [Security.Cryptography.RSA]::Create(2048)
try {
    $request = [Security.Cryptography.X509Certificates.CertificateRequest]::new(
        'CN=Expired test certificate', $rsa, [Security.Cryptography.HashAlgorithmName]::SHA256,
        [Security.Cryptography.RSASignaturePadding]::Pkcs1)
    $now = [DateTimeOffset]::UtcNow
    $expired = $request.CreateSelfSigned($now.AddDays(-2), $now.AddDays(-1))
    try { [IO.File]::WriteAllText($expiredPath, $expired.ExportCertificatePem()) } finally { $expired.Dispose() }
} finally { $rsa.Dispose() }
$inputs.Certificate = $expiredPath
Assert-StageRejected 'outside its validity period'
$inputs.Certificate = "$client/ca.pem"
Assert-StageRejected 'depot'
$depot = Join-Path $maps 'depot'
$null = New-Item -ItemType Junction -Path $depot -Target (Resolve-Path -LiteralPath "$client/maps/depot").Path
try { Assert-StageRejected 'Linked client input' } finally { [IO.Directory]::Delete($depot) }
& $stage @inputs -Maps "$client/maps/" | Out-Null
$config = Get-Content -LiteralPath "$destination/service.json" -Raw | ConvertFrom-Json
Assert-Check ($config.origin -ceq 'https://xn--80afo7a.example:29453') 'Invalid international domain'

$update = @('update',$install,'beta',$mirror)
$active = @('root',$install,'beta')
$rollback = @('rollback',$install,'beta')
$null = Invoke-Installer @('update',$install,'beta','http://localhost:1234') -Reject
$null = Invoke-Installer @('update',$install,'../beta',$mirror) -Reject
Publish-TestRelease 1
$initial = [IO.File]::ReadAllText($head)
$apiCa = Join-Path $client 'ca.pem'
$originalCa = [IO.File]::ReadAllBytes($apiCa)
function Assert-PublicationRejected([string] $Reason, [string] $NewObject) {
    $failure = $null
    try { Publish-TestRelease 2 } catch { $failure = $_.Exception }
    Assert-Check ($failure -and $failure.Message.Contains($Reason)) "Unexpected publication result: $failure"
    Assert-Check ([IO.File]::ReadAllText($head) -ceq $initial) 'Invalid release changed the channel'
    if ($NewObject) {
        $hash = (Get-FileHash -LiteralPath $NewObject).Hash.ToLowerInvariant()
        Assert-Check (!(Test-Path -LiteralPath "$mirror/objects/$hash")) 'Invalid object reached the mirror'
    }
}
try {
    [IO.File]::Copy($expiredPath, $apiCa, $true)
    Assert-PublicationRejected 'outside its validity period' $apiCa
    [IO.File]::WriteAllBytes($apiCa, $originalCa)
    [IO.File]::AppendAllText($apiCa, [IO.File]::ReadAllText($expiredPath))
    Assert-PublicationRejected 'exactly one public CA certificate' $apiCa
    [IO.File]::WriteAllText($apiCa, [Text.Encoding]::ASCII.GetString($originalCa), [Text.Encoding]::Unicode)
    Assert-PublicationRejected 'exactly one public CA certificate' $apiCa
    [IO.File]::WriteAllBytes($apiCa, [byte[]]::new(64KB + 1))
    Assert-PublicationRejected 'Invalid client size for ca.pem' $apiCa
} finally { [IO.File]::WriteAllBytes($apiCa, $originalCa) }
$service = Join-Path $client 'service.json'
$originalService = [IO.File]::ReadAllBytes($service)
try {
    $valid = '{"origin":"https://localhost"}'
    foreach ($invalid in '{"origin":"http://localhost"}', '{"origin":"https://host/path"}',
             '{"origin":"https://a","origin":"https://b"}', '{"origin":"https://a","extra":1}',
             '{"origin":"https://host\u0000"}', $valid.PadRight(4097)) {
        [IO.File]::WriteAllText($service, $invalid)
        Assert-PublicationRejected 'Client validation failed' $service
    }
} finally { [IO.File]::WriteAllBytes($service, $originalService) }
$game = Join-Path $client 'KinetiK.exe'
try {
    [IO.File]::AppendAllText($game, 'different build')
    Assert-PublicationRejected 'Client executable does not match the trusted build' $game
} finally { [IO.File]::Copy("$Payload/KinetiK.exe", $game, $true) }
$archive = Join-Path $client 'maps/depot/windows-client.kpak'
$backup = Join-Path $root 'depot.kpak'
[IO.File]::Copy($archive, $backup)
try {
    [IO.File]::Copy("$client/maps/terrasses/windows-client.kpak", $archive, $true)
    $maps = "$client/maps"
    $destination = Join-Path $root 'Несовместимая карта'
    $inputs.Destination = $destination
    Assert-StageRejected 'Map identity or revision mismatch'
    Assert-PublicationRejected 'Map identity or revision mismatch'
    [IO.File]::Copy($backup, $archive, $true)
    $stream = [IO.File]::Open($archive, 'Open', 'ReadWrite', 'None')
    try {
        $stream.Position = $stream.Length - 1
        $byte = $stream.ReadByte()
        $stream.Position = $stream.Length - 1
        $stream.WriteByte($byte -bxor 1)
    } finally { $stream.Dispose() }
    Assert-PublicationRejected 'Client validation failed' $archive
} finally { [IO.File]::Copy($backup, $archive, $true) }
$parts = Join-Path $client 'maps/depot/vehicle-parts.txt'
$originalParts = [IO.File]::ReadAllBytes($parts)
try {
    $lines = [IO.File]::ReadAllLines($parts)
    $lines[0] = $lines[-1]
    [IO.File]::WriteAllLines($parts, $lines)
    Assert-PublicationRejected 'Vehicle bindings do not match the map' $parts
} finally { [IO.File]::WriteAllBytes($parts, $originalParts) }
$metadata = Join-Path $client 'maps/depot/map.json'
$originalMetadata = [IO.File]::ReadAllBytes($metadata)
try {
    $map = Get-Content -LiteralPath $metadata -Raw | ConvertFrom-Json
    $map.revision = '0' * 64
    $map | ConvertTo-Json | Set-Content -LiteralPath $metadata -Encoding utf8NoBOM
    Assert-PublicationRejected 'Map identity or revision mismatch' $metadata
} finally { [IO.File]::WriteAllBytes($metadata, $originalMetadata) }
$body = $initial.Substring($initial.IndexOf([char]10) + 1)
Write-SignedFixture $body -Untrusted
$null = Invoke-Installer $update -Reject
Assert-Check (!(Test-Path -LiteralPath "$install/beta/state")) 'Untrusted publisher activated'
foreach ($invalid in '../secret.exe','maps/../KinetiK.exe','kinetik.exe','Studio.exe','x:y.exe','linux-server.kpak','ca.pem') {
    Write-SignedFixture $body.Replace('KinetiK.exe',$invalid)
    $null = Invoke-Installer $update -Reject
}
foreach ($size in '0','268435457','18446744073709551616') {
    Write-SignedFixture ($body -creplace ' [0-9]+ KinetiK\.exe', " $size KinetiK.exe")
    $null = Invoke-Installer $update -Reject
}
Assert-Check (!(Test-Path -LiteralPath "$install/beta/a")) 'Invalid manifest reached staging'
[IO.File]::WriteAllText($head, $initial.Replace('0.15.1','1.0.0'))
$null = Invoke-Installer $update -Reject
[IO.File]::WriteAllText($head, $initial)
$first = Invoke-Installer $update
Assert-Check ($first -match 'active=0.15.1') 'Initial activation failed'
$one = Invoke-Installer $active
$null = Invoke-Installer $rollback -Reject
Assert-Check ((Invoke-Installer @('audit',$one)) -eq 'verified=0.15.1 protocol=8') 'Wrong signed protocol'
Publish-TestRelease 1
Assert-Check ((Invoke-Installer $update) -eq 'current=0.15.1') 'Re-signing triggered a download'
Assert-Check ((Invoke-Installer $active) -eq $one) 'Re-signing changed active slot'

# Valid signatures cannot authorize a cross-channel update or conflicting generation.
Publish-TestRelease 1 'dev'
Copy-Item -LiteralPath "$mirror/dev.krel" -Destination $head -Force
$null = Invoke-Installer $update -Reject
$null = Invoke-Installer @('update',$install,'dev',$mirror)
$dev = Invoke-Installer @('root',$install,'dev')
Assert-Check ($dev -ne $one) 'Channels share an active directory'
$changed = Join-Path $client 'service.json'
[IO.File]::AppendAllText($changed, (' ' * 1024))
Publish-TestRelease 1
$null = Invoke-Installer $update -Reject
Publish-TestRelease 2
$second = [IO.File]::ReadAllText($head)
$object = Join-Path $mirror ('objects/' + (Get-FileHash -LiteralPath $changed).Hash.ToLowerInvariant())
$bytes = [IO.File]::ReadAllBytes($object)
$damaged = $bytes.Clone()
$damaged[0] = $damaged[0] -bxor 1
[IO.File]::WriteAllBytes($object,$damaged)
$null = Invoke-Installer $update -Reject
Assert-Check ((Invoke-Installer $active) -eq $one) 'Incorrect digest switched active version'
[IO.File]::WriteAllBytes($object, $bytes[0..511])
$null = Invoke-Installer $update -Reject
Assert-Check ((Invoke-Installer $active) -eq $one) 'Interrupted transfer switched active version'
[IO.File]::WriteAllBytes($object,$bytes)
Publish-TestRelease 2
$resigned = [IO.File]::ReadAllText($head)
Assert-Check ($resigned -cne $second) 'Expected a new PSS signature'
$second = $resigned
$updated = Invoke-Installer $update
Assert-Check ($updated -match 'downloaded=1 reused=23 resumed=1') "Not incremental or resumed: $updated"
$two = Invoke-Installer $active
Assert-Check ($one -ne $two) 'Activation did not switch directories'
Assert-Check ((Invoke-Installer @('root',$install,'dev')) -eq $dev) 'Beta update modified dev'
# A corrupted partial prefix must not poison every subsequent resume.
Publish-TestRelease 2 'dev'
$devUpdate = @('update',$install,'dev',$mirror)
[IO.File]::WriteAllBytes($object,$damaged[0..511])
$null = Invoke-Installer $devUpdate -Reject
[IO.File]::WriteAllBytes($object,$bytes)
Assert-Check ((Invoke-Installer $devUpdate) -match 'downloaded=1 reused=23 resumed=0') 'Corrupt prefix blocked full retry'
$devFixed = Invoke-Installer @('root',$install,'dev')
Assert-Check ((Get-FileHash "$devFixed/service.json").Hash -eq (Get-FileHash $changed).Hash) 'Retry did not restore original object'
# A damaged signature on an otherwise identical receipt forces a fresh transfer.
Publish-TestRelease 2 'stable'
$stableUpdate = @('update',$install,'stable',$mirror)
[IO.File]::WriteAllBytes($object,$bytes[0..511])
$null = Invoke-Installer $stableUpdate -Reject
$receipt = Join-Path $install 'stable/a/release.krel'
$signed = [IO.File]::ReadAllText($receipt)
[IO.File]::WriteAllText($receipt, ('0' * 768) + $signed.Substring(768))
[IO.File]::WriteAllBytes($object,$bytes)
Assert-Check ((Invoke-Installer $stableUpdate) -match ' resumed=0$') 'Invalid receipt authorized resume'
Assert-Check ((Invoke-Installer @('audit',(Invoke-Installer @('root',$install,'stable')))) -eq 'verified=0.15.2 protocol=8') 'Stable recovery failed'
[IO.File]::WriteAllText($head,$initial)
$null = Invoke-Installer $update -Reject
$null = Invoke-Installer $rollback
Assert-Check ((Invoke-Installer $active) -eq $one) 'Rollback did not select previous client'
$null = Invoke-Installer $update -Reject
[IO.File]::WriteAllText($head,$second)
[IO.File]::WriteAllBytes($object,$bytes[0..511])
try {
    $reactivated = Invoke-Installer $update
    Assert-Check ($reactivated -eq 'active=0.15.2 downloaded=0 reused=24 resumed=0') 'Rollback lost verified release'
    Assert-Check ((Invoke-Installer $active) -eq $two) 'Reactivation copied the existing slot'
    $null = Invoke-Installer $rollback
    [IO.File]::AppendAllText("$two/service.json", 'damaged')
    $null = Invoke-Installer $update -Reject
    Assert-Check ((Invoke-Installer $active) -eq $one) 'Damaged release reactivated'
} finally { [IO.File]::WriteAllBytes($object,$bytes) }
Assert-Check ((Invoke-Installer $update) -match 'downloaded=1 reused=23 resumed=1') 'Recovery after rollback failed'

# No input writes via junctions, no unverified fallback to a damaged client.
$third = Invoke-Installer $active
[IO.File]::AppendAllText("$third/ca.pem", 'damaged')
$null = Invoke-Installer $active -Reject
$repair = Invoke-Installer $update
Assert-Check ($repair -match 'downloaded=[01] reused=2[34]') "Unexpected repair: $repair"
$fixed = Invoke-Installer $active
Assert-Check ((Get-FileHash "$fixed/ca.pem").Hash -eq (Get-FileHash "$client/ca.pem").Hash) 'Repair changed certificate'
[IO.File]::WriteAllText("$fixed/debug.pdb", 'unlisted')
$null = Invoke-Installer $active -Reject
$null = Invoke-Installer $update
$clean = Invoke-Installer $active
Assert-Check (!(Test-Path "$clean/debug.pdb")) 'Unlisted files were copied'
[IO.File]::AppendAllText($changed, ' ')
Publish-TestRelease 3
$lock = [IO.File]::Open("$install/beta/install.lock", 'Open', 'ReadWrite', 'None')
try { $null = Invoke-Installer $update -Reject } finally { $lock.Dispose() }
Assert-Check ((Invoke-Installer $active) -eq $clean) 'Busy installation changed'
# Deny replacement of the activation record after the new slot is complete.
$state = Join-Path $install 'beta/state'
$before = (Get-FileHash -LiteralPath $state).Hash
$reader = [IO.File]::Open($state, 'Open', 'Read', 'Read')
try {
    Assert-Check ((Invoke-Installer $update -Reject) -ceq 'Activation interrupted') 'Unexpected activation failure'
} finally { $reader.Dispose() }
Assert-Check ((Get-FileHash -LiteralPath $state).Hash -eq $before) 'Interrupted activation changed state'
Assert-Check ((Invoke-Installer $active) -eq $clean) 'Interrupted activation changed active slot'
Assert-Check ((Invoke-Installer @('audit',$clean)) -eq 'verified=0.15.2 protocol=8') 'Previous client damaged'
$retry = Invoke-Installer $update
Assert-Check ($retry -eq 'active=0.15.3 downloaded=0 reused=24 resumed=0') "Unexpected activation retry: $retry"
Assert-Check ((Get-FileHash "$(Invoke-Installer $active)/service.json").Hash -eq (Get-FileHash $changed).Hash) 'Staged update lost'
$latest = [IO.File]::ReadAllText($head)
$reader = [IO.File]::Open($head, 'Open', 'Read', 'Read')
try {
    $blocked = $false
    try { Publish-TestRelease 4 } catch [UnauthorizedAccessException], [IO.IOException] { $blocked = $true }
    Assert-Check ($blocked -and [IO.File]::ReadAllText($head) -ceq $latest) 'Locked feed changed'
} finally { $reader.Dispose() }
Assert-Check (!(Get-ChildItem -LiteralPath $mirror -Recurse -Filter '*.tmp')) 'Partial release left on mirror'
Assert-Check ([IO.File]::ReadAllText("$install/beta/quarantine-$(Split-Path -Leaf $fixed)/debug.pdb") -ceq 'unlisted') 'Foreign file lost'

$linked = Join-Path $root 'Переадресация'
$other = Join-Path $root 'Вне установки'
$null = [IO.Directory]::CreateDirectory($other)
$null = New-Item -ItemType Junction -Path $linked -Target $other
$null = Invoke-Installer @('update',$linked,'beta',$mirror) -Reject
Assert-Check (!(Get-ChildItem -LiteralPath $other -Force)) 'Installer followed junction'
[IO.Directory]::Delete($linked)
[IO.File]::WriteAllText("$client/studio.exe",'private')
$blocked = $false
try { Publish-TestRelease 4 } catch { $blocked = $true }
Assert-Check ($blocked -and [IO.File]::ReadAllText($head) -ceq $latest) 'Private files published'
Write-Host "Validated public Windows installation in $root"
