#Requires -Version 7.3
param(
    [Parameter(Mandatory)]
    [string] $BuildDirectory,
    [ValidateRange(1, 65534)]
    [int] $Port = 28832,
    [string] $OutputDirectory = (Join-Path $PSScriptRoot '../../temp/phase11/tdm')
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'fleet-session.ps1')

$forge = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'tools/forge/map/kinetik-forge-map.exe')).Path
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$stage = Join-Path $output "Карта командного боя $([guid]::NewGuid().ToString('N'))"
$null = [IO.Directory]::CreateDirectory($stage)
$source = Join-Path $stage 'Арена.scene.json'
$packages = Join-Path $stage 'Пакеты карты'
$scene = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'fleet.scene.json') | ConvertFrom-Json
$scene.entities[0].components[0].position = @(0, 0.88, 7)
$scene.entities[1].components[0].position = @(0, 0.88, 3.9)
$scene.entities[0].components[0].scale[2] = 3
$scene.entities[1].components[0].scale[2] = 3
# Move both destructible gates away from the two chassis and their spawn points.
$scene.entities[2].components[0].position = @(-7, 1, -24)
$scene.entities[3].components[0].position = @(7, 1, -24)
$scene | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $source -Encoding utf8NoBOM

& $forge $source (Join-Path $PSScriptRoot 'assets') $packages
if ($LASTEXITCODE) { throw "Forge exited with code $LASTEXITCODE" }

foreach ($mode in 'combat', 'draw') {
    $rule = if ($mode -eq 'combat') { '15,2,1' } else { '2,2,1' }
    $sessionPort = if ($mode -eq 'combat') { $Port } else { $Port + 1 }
    $expectedScore = if ($mode -eq 'combat') { '2:0' } else { '0:0' }
    $runLogs = Join-Path $stage $mode
    Invoke-NetworkSession $BuildDirectory $packages $runLogs $sessionPort '' $false -ClientFile 'kinetik-tdm-client.exe' `
        -ServerOptions ($fleet + @('--tdm', $rule)) -Scenario {
            $first = Start-SessionChild 'team-one' $client @($clientPackage, $endpoint, '1', $mode)
            Wait-SessionStage $first 10 'seat=1 waiting=1'
            $second = Start-SessionChild 'team-two' $client @($clientPackage, $endpoint, '2', $mode)
            Wait-SessionStage @($first, $second) 25
            foreach ($peer in $first, $second) {
                $result = Read-SessionOutput $peer
                if (-not $result.Contains("score=$expectedScore ")) {
                    throw "$($peer.Role) did not report the expected final score $expectedScore"
                }
            }
        }
}
