#Requires -Version 7.3
. (Join-Path $PSScriptRoot '../network/child-process.ps1')

# Both the visible demo and headless checks use the same fleet.scene.json seats.
$fleet = @(
    '--tracked', '9d7417d0-9ce3-4793-83be-000000000001',
    '--wheeled', '9d7417d0-9ce3-4793-83be-000000000002'
)

$teamFleet = $fleet + @(
    '--tracked', '9d7417d0-9ce3-4793-83be-000000000003',
    '--wheeled', '9d7417d0-9ce3-4793-83be-000000000004'
)

function Get-FleetParts([string] $PackageDirectory) {
    $file = Get-Item -LiteralPath (Join-Path $PackageDirectory 'vehicle-parts.txt')
    if ($file.PSIsContainer -or $file.LinkType -or !$file.Length -or $file.Length -gt 32KB) {
        throw 'Expected a regular, nonempty vehicle-parts.txt in the fleet package'
    }
    $bindings = [Collections.Generic.List[string]]::new()
    $utf8 = [Text.UTF8Encoding]::new($false, $true)
    foreach ($line in [IO.File]::ReadAllLines($file.FullName, $utf8)) {
        # Sandbox validates canonical UUIDs, mesh ownership and drive layout.
        if ($line -cnotmatch '\A[0-9a-f-]{36}:[0-9a-f-]{36}:[a-z-]+\z') {
            throw 'Expected one <instance-uuid>:<chassis-uuid>:<role> per line in vehicle-parts.txt'
        }
        $bindings.Add('--part')
        $bindings.Add($line)
    }
    if (!$bindings.Count) { throw 'No vehicle parts were supplied' }
    return $bindings.ToArray()
}

function Get-FleetWheeledFlag([string[]] $Bindings) {
    if ($Bindings -cmatch ':left-middle$') { return '--wheeled-6x6' }
    if ($Bindings -cmatch ':left-tandem$') { return '--wheeled-8x8' }
    return '--wheeled'
}

# Validate every seat instead of assuming a constant count across drive layouts and grades.
function Assert-BenchmarkParts([string[]] $Bindings) {
    $lines = @($Bindings | Where-Object { $_ -cne '--part' })
    $groups = @($lines | Group-Object { ($_ -split ':')[1] })
    if ($groups.Count -ne 16) { throw 'Expected eight pairs of BTR models' }
    $seen = [Collections.Generic.HashSet[string]]::new()
    foreach ($group in $groups) {
        $roles = @(foreach ($line in $group.Group) {
            $id, $owner, $role = $line -split ':'
            if (!$seen.Add($id)) { throw "Duplicate BTR part $id" }
            $role
        })
        $expected = @('top','fixed','fixed','hull-near','hull-mid','hull-far')
        if ($roles -contains 'fan-c') { $expected += 'fan-c' }
        elseif ($roles -match '^fan-') { $expected += 'fan-l','fan-r' }
        foreach ($side in 'left','right') {
            if ([int]$group.Name.Substring(24) % 2) {
                $drive = if ($roles -contains 'left-crawler') { 'crawler' } else { 'sprint' }
                $expected += "$side-$drive"
                $expected += @("$side-roller") * (@{sprint=5; crawler=7}[$drive])
            } else {
                $expected += "$side-front","$side-rear"
                if ($roles -contains 'left-middle') { $expected += "$side-middle" }
                elseif ($roles -contains 'left-tandem') { $expected += "$side-tandem","$side-rear" }
            }
        }
        if (Compare-Object ($expected | Sort-Object) ($roles | Sort-Object) -CaseSensitive) {
            throw "Incomplete BTR model for $($group.Name)"
        }
    }
}

function Start-FleetDrivers {
    Start-SessionClient 'tracked'
    Start-SessionClient 'wheeled'
}

function New-TeamMatchPackage([string] $Forge, [string] $Stage, [switch] $HudFixture, [switch] $BlockedSpawn,
                              [switch] $FullRoster, [switch] $Moving, [switch] $SpawnWalls, [switch] $SolidBarrier,
                              [switch] $BotTeams) {
    if (($SpawnWalls -or $SolidBarrier) -and !$Moving) { throw 'Walls require the moving arena' }
    if ($FullRoster -and ($HudFixture -or $BlockedSpawn)) { throw 'Full roster requires the gate arena' }
    if ($Moving -and ($FullRoster -or $HudFixture -or $BlockedSpawn)) { throw 'Moving match requires its own arena' }
    if ($BotTeams -and ($FullRoster -or $HudFixture -or $BlockedSpawn -or $Moving)) {
        throw 'Bot teams require their own arena'
    }
    $source = Join-Path $stage 'РђСЂРµРЅР°.scene.json'
    $packages = Join-Path $stage 'РџР°РєРµС‚С‹ РєР°СЂС‚С‹'
    $scene = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'fleet.scene.json') | ConvertFrom-Json
    $scene.entities[0].components[0].position = @(0, 0.88, 7)
    $scene.entities[1].components[0].position = @(0, 0.88, 3.9)
    $scene.entities[0].components[0].scale[2] = 3
    $scene.entities[1].components[0].scale[2] = 3
    if ($BotTeams) {
        $floor = $scene.entities[4]
        $floor.components[0].position = @(0, -0.25, 0)
        $floor.components[0].scale = @(56, 0.5, 56)
        $templates = $scene.entities[0..1] | ConvertTo-Json -Depth 12
        $vehicles = foreach ($lane in 0..1) {
            $pair = $templates | ConvertFrom-Json
            $x = 8 * $lane - 4
            $pair[0].id = '9d7417d0-9ce3-4793-83be-{0:d12}' -f (2 * $lane + 1)
            $pair[1].id = '9d7417d0-9ce3-4793-83be-{0:d12}' -f (2 * $lane + 2)
            $pair[0].components[0].position = @($x, 0.88, 14)
            $pair[1].components[0].position = @($x, 0.88, -14)
            $pair[1].components[0].rotation = @(0, 1, 0, 0)
            $pair
        }
        $scene.entities = $vehicles + $floor
    } elseif ($HudFixture -or $BlockedSpawn) {
        # Two vehicles and one neutral floor share a mesh and finish. No offscreen
        # scenery can split their batch when the viewport aspect changes.
        $scene.entities = $scene.entities[0, 1, 4]
        if ($BlockedSpawn) {
            # The light crate settles on the second chassis after it leaves its elevated start.
            # This occupies the original spawn without intersecting either initial body.
            $scene.entities[1].components[0].position[1] = 1.35
            $crate = $scene.entities[1] | ConvertTo-Json -Depth 12 | ConvertFrom-Json
            $crate.id = '9d7417d0-9ce3-4793-83be-000000000006'
            $crate.components[0].position[1] = 3
            $crate.components[0].scale = @(0.7, 0.6, 0.7)
            ($crate.components | Where-Object type -eq 'kinetik.rigid_body').massKg = 5
            $scene.entities += $crate
        }
        foreach ($entity in $scene.entities) {
            ($entity.components | Where-Object type -eq 'kinetik.mesh').finish = 'chalk'
        }
    } else {
        if ($Moving) {
            # Both drivers approach the central gate under normal forward input.
            $scene.entities[1].components[0].position[2] = -7
            $scene.entities[1].components[0].rotation = @(0, 1, 0, 0)
            $scene.entities[2].components[0].position = @(0, 1, 0)
        } else {
            # Leave 5 cm clearance on either side of the gate between the two hulls.
            $scene.entities[1].components[0].position[2] = 3.8
            $scene.entities[2].components[0].position = @(0, 1, 5.4)
        }
        # The second gate stays outside the interaction area for the entire match.
        $scene.entities[2].components[0].scale[2] = 0.1
        $scene.entities[3].components[0].position = @(7, 1, -24)
    }
    if ($SolidBarrier) {
        $barrier = $scene.entities[2]
        $barrier.components = @($barrier.components | Where-Object type -ne 'kinetik.destructible_segment')
        $barrier.components += $scene.entities[4].components | Where-Object type -eq 'kinetik.rigid_body'
        $barrier.components[0].scale = @(4, 2, 1)
    }
    if ($SpawnWalls) {
        # Outside interaction range, both bots must move after the gate opens.
        # Keep the tighter turn around the solid barrier in its own scenario.
        $start = $SolidBarrier ? 7 : 16
        $scene.entities[0].components[0].position[2] = $start
        $scene.entities[1].components[0].position[2] = -$start
        # A 10 cm physical gap behind each chassis is inside its conservative
        # 1.69 m turning radius. Both drivers must still be able to drive out.
        $template = $scene.entities[4] | ConvertTo-Json -Depth 12
        foreach ($i in 0..1) {
            $wall = $template | ConvertFrom-Json
            $wall.id = '9d7417d0-9ce3-4793-83be-{0:d12}' -f ($scene.entities.Count + 1)
            $wall.components[0].position = @(0, 1, (($start + 2.1) * (1 - 2 * $i)))
            $wall.components[0].scale = @(8, 2, 1)
            $scene.entities += $wall
        }
    }
    if ($FullRoster) {
        # Keep the entity order deterministic across both packages and all clients.
        $templates = $scene.entities[0..2] | ConvertTo-Json -Depth 12
        $floor = $scene.entities[4]
        $floor.id = '9d7417d0-9ce3-4793-83be-000000000025'
        $gates = @()
        $vehicles = foreach ($lane in 0..7) {
            $pair = $templates | ConvertFrom-Json
            foreach ($entity in $pair) {
                $entity.components[0].position[0] = ($lane - 3.5) * 2.5
            }
            $pair[0].id = '9d7417d0-9ce3-4793-83be-{0:d12}' -f (2 * $lane + 1)
            $pair[1].id = '9d7417d0-9ce3-4793-83be-{0:d12}' -f (2 * $lane + 2)
            $pair[2].id = '9d7417d0-9ce3-4793-83be-{0:d12}' -f (17 + $lane)
            $pair[2].components[0].scale[0] = 2
            $gates += $pair[2]
            $pair[0, 1]
        }
        $scene.entities = $vehicles + $gates + $floor
    }
    $scene | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $source -Encoding utf8NoBOM

    & $Forge $source (Join-Path $PSScriptRoot 'assets') $packages | Out-Host
    if ($LASTEXITCODE) { throw "Forge exited with code $LASTEXITCODE" }
    return $packages
}
