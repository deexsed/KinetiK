#Requires -Version 7.3
using namespace System.Security.Cryptography
using namespace System.Security.Cryptography.X509Certificates
using namespace System.Net
using namespace System.Net.Sockets

param([switch] $HostedRunner)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
if (!$IsWindows) { throw 'WinHTTP requires Windows' }
if ($HostedRunner -and ($env:GITHUB_ACTIONS -cne 'true' -or $env:KINETIK_RUNNER -cne 'github-hosted')) {
    throw 'Machine trust changes require an ephemeral GitHub-hosted runner'
}
. "$PSScriptRoot/../../tools/distribution/test-helpers.ps1"
$repo = (Resolve-Path "$PSScriptRoot/../..").Path
$build = Join-Path $repo 'builds/installer-https'
$work = Join-Path $repo "temp/phase14/https/$([guid]::NewGuid().ToString('N'))"
$install = Join-Path $work 'Проверка обновления'
$feed = Join-Path $work 'feed'
$null = [IO.Directory]::CreateDirectory("$feed/objects")
$exe = "$build/kinetik-install.exe"

# Synthetic objects test transport and signature handling. Never launch this payload.
function New-TestFeed([int] $Generation) {
    $records = foreach ($name in $layout) {
        $data = [Text.Encoding]::UTF8.GetBytes($name)
        if ($Generation -eq 2 -and $name -ceq 'KinetiK.exe') {
            $data = [RandomNumberGenerator]::GetBytes(256KB)
        }
        $hash = [Convert]::ToHexString([SHA256]::HashData($data)).ToLowerInvariant()
        [IO.File]::WriteAllBytes("$feed/objects/$hash", $data)
        "$hash $($data.Length) $name"
    }
    $body = (@('KinetiK/1','beta',"$Generation","0.1.$Generation",'8') + $records) -join "`n"
    $body += "`n"
    $signature = $publisher.SignData([Text.Encoding]::ASCII.GetBytes($body),
        [HashAlgorithmName]::SHA256, [RSASignaturePadding]::Pss)
    [IO.File]::WriteAllText("$feed/beta.krel", [Convert]::ToHexString($signature).ToLowerInvariant() + "`n" + $body)
    return $records[0].Split(' ')[0]
}

$serve = {
    param($listener, $certificate, $feed, $state)
    $ErrorActionPreference = 'Stop'
    while (!$state.stop) {
        try { $client = $listener.AcceptTcpClient() } catch { if ($state.stop) { break }; throw }
        try {
            $client.ReceiveTimeout = $client.SendTimeout = 5000
            $tls = [Net.Security.SslStream]::new($client.GetStream())
            $reader = $null
            try {
                $tls.AuthenticateAsServer($certificate)
                $reader = [IO.StreamReader]::new($tls, [Text.Encoding]::ASCII, $false, 1024, $true)
                $line = $reader.ReadLine()
                if (!$line) { continue }
                if ($line -cnotmatch '^GET /(beta\.krel|objects/[0-9a-f]{64}) HTTP/1\.1$') { throw 'Invalid request' }
                $file = $Matches[1]
                $offset = 0
                while ($line = $reader.ReadLine()) {
                    if ($line -match '^Range: bytes=(\d+)-$') { $offset = [int]$Matches[1] }
                }
                $bytes = [IO.File]::ReadAllBytes("$feed/$file")
                $status = '200 OK'
                $extra = ''
                if ($offset) {
                    $state.range = $offset
                    $status = '206 Partial Content'
                    $start = if ($state.badRange) { $offset + 1 } else { $offset }
                    $extra = "Content-Range: bytes $start-$($bytes.Length - 1)/$($bytes.Length)`r`n"
                }
                $length = $bytes.Length - $offset
                $header = "HTTP/1.1 $status`r`n${extra}Content-Length: $length`r`nConnection: close`r`n`r`n"
                $tls.Write([Text.Encoding]::ASCII.GetBytes($header))
                if ($state.interrupt -and $file -ceq $state.object) { $length = 96KB }
                if (!$offset -or !$state.badRange) { $tls.Write($bytes, $offset, $length) }
                $null = $tls.ShutdownAsync().GetAwaiter().GetResult()
            } catch [System.Security.Authentication.AuthenticationException], [IO.IOException] {
                if (!$state.untrusted) { throw }
            } finally {
                if ($reader) { $reader.Dispose() }
                $tls.Dispose()
            }
        } finally { $client.Dispose() }
    }
}

$publisher = [RSA]::Create(3072)
$tlsKey = [RSA]::Create(2048)
$listener = [TcpListener]::new([IPAddress]::Loopback, 0)
$state = [hashtable]::Synchronized(@{untrusted=$true})
$job = $cert = $store = $leaf = $null
try {
    [IO.File]::WriteAllBytes("$work/publisher.der", $publisher.ExportSubjectPublicKeyInfo())
    cmake -S "$repo/tools/distribution" -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DKINETIK_PUBLISHER_KEY=$work/publisher.der"
    if ($LASTEXITCODE) { throw 'Cannot configure standalone installer' }
    cmake --build $build --clean-first --target kinetik-install kinetik-response-tests
    if ($LASTEXITCODE) { throw 'Cannot build installer' }
    ctest --test-dir $build --output-on-failure
    if ($LASTEXITCODE) { throw 'Response test failed' }
    $layout = @(& $exe layout)
    Assert-Check (!$LASTEXITCODE -and $layout[0] -ceq 'KinetiK.exe') 'Missing public inventory'
    $null = New-TestFeed 1
    $request = [CertificateRequest]::new('CN=127.0.0.1', $tlsKey, [HashAlgorithmName]::SHA256, [RSASignaturePadding]::Pkcs1)
    $san = [SubjectAlternativeNameBuilder]::new()
    $san.AddIpAddress([IPAddress]::Loopback)
    $request.CertificateExtensions.Add($san.Build())
    $request.CertificateExtensions.Add([X509BasicConstraintsExtension]::new($false,$false,0,$true))
    $usage = [OidCollection]::new()
    $null = $usage.Add([Oid]::new('1.3.6.1.5.5.7.3.1'))
    $request.CertificateExtensions.Add([X509EnhancedKeyUsageExtension]::new($usage,$true))
    $now = [DateTimeOffset]::UtcNow
    # Schannel needs an OS-managed key handle. Dispose the imported key after the test.
    $generated = $request.CreateSelfSigned($now.AddMinutes(-2),$now.AddMinutes(15))
    try {
        $cert = [X509Certificate2]::new($generated.Export([X509ContentType]::Pfx))
    } finally { $generated.Dispose() }
    $listener.Start()
    $url = "https://127.0.0.1:$($listener.LocalEndpoint.Port)"
    $job = Start-ThreadJob -ScriptBlock $serve -ArgumentList $listener,$cert,$feed,$state
    $update = @('update',$install,'beta',$url)
    $active = @('root',$install,'beta')
    $failure = Invoke-Installer $update -Reject
    Assert-Check ($failure -match 'WinHTTP 12175' -and !(Test-Path "$install/beta/state")) "Untrusted TLS: $failure"
    $state.untrusted = $false
    if ($HostedRunner) {
        # Trust only this short-lived loopback leaf in the disposable runner.
        $store = [X509Store]::new([StoreName]::Root, [StoreLocation]::LocalMachine)
        $store.Open([OpenFlags]::ReadWrite)
        $leaf = [X509Certificate2]::new($cert.RawData)
        $store.Add($leaf)
    } else {
        # Locally validate the signed fixtures via disk and the TLS server via curl.
        $update[3] = $feed
        [IO.File]::WriteAllText("$work/leaf.pem", $cert.ExportCertificatePem())
    }
    $initial = Invoke-Installer $update
    Assert-Check ($initial -eq "active=0.1.1 downloaded=$($layout.Count) reused=0 resumed=0") $initial
    $previous = Invoke-Installer $active
    $state.object = 'objects/' + (New-TestFeed 2)
    $state.interrupt = $true
    if (!$HostedRunner) {
        $argsTls = @('--noproxy','*','--cacert',"$work/leaf.pem",'--max-time','10','--silent',
                     '--output',"$work/object","$url/$($state.object)")
        curl.exe @argsTls
        Assert-Check ($LASTEXITCODE -in 18,56 -and (Get-Item "$work/object").Length -eq 96KB) "Expected partial curl download, got $LASTEXITCODE"
        $state.interrupt = $false
        curl.exe --continue-at - @argsTls
        Assert-Check (!$LASTEXITCODE -and $state.range -eq 96KB -and
            (Get-FileHash "$work/object").Hash -eq (Get-FileHash "$feed/$($state.object)").Hash) 'TLS fixture resume failed'
        $null = Invoke-Installer $update
        Write-Host 'Local TLS fixture and untrusted WinHTTP checks passed. Trusted WinHTTP requires hosted CI.'
    } else {
        $null = Invoke-Installer $update -Reject
        $partial = (Get-Item -LiteralPath "$install/beta/b/KinetiK.exe").Length
        Assert-Check ($partial -gt 0 -and $partial -le 96KB) "Invalid partial size: $partial"
        Assert-Check ((Invoke-Installer $active) -ceq $previous) 'Interrupted transfer changed active client'
        $state.interrupt = $false
        $state.badRange = $true
        $failure = Invoke-Installer $update -Reject
        Assert-Check ($failure -match 'Unexpected HTTP range') "Wrong range accepted: $failure"
        Assert-Check ((Invoke-Installer $active) -ceq $previous) 'Bad range changed active client'
        $state.badRange = $false
        $state.range = 0
        $result = Invoke-Installer $update
        Assert-Check ($state.range -eq $partial -and
            $result -eq "active=0.1.2 downloaded=1 reused=$($layout.Count-1) resumed=1") "Resume failed: $result"
        Write-Host "Trusted WinHTTP passed. Offset $partial, $result"
    }
    $root = Invoke-Installer $active
    Assert-Check ($root -cne $previous -and (Invoke-Installer @('audit',$root)) -eq 'verified=0.1.2 protocol=8') 'Audit failed'
} finally {
    try {
        if ($leaf) {
            $store.Remove($leaf)
            Assert-Check (!$store.Certificates.Contains($leaf)) 'Test leaf still trusted after cleanup'
        }
    } finally {
        if ($store) { $store.Dispose() }
        if ($leaf) { $leaf.Dispose() }
        $state.stop = $true
        $listener.Stop()
        if ($job) { Receive-Job -Job $job -Wait -AutoRemoveJob -ErrorAction Continue }
        if ($cert) { $cert.Dispose() }
        $tlsKey.Dispose()
        $publisher.Dispose()
    }
}
