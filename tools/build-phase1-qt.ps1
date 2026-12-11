#Requires -Version 7.3
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string] $ArchiveDirectory,

    [string] $WorkDirectory = (Join-Path $PSScriptRoot '../builds/q'),

    [ValidateRange(1, 64)]
    [int] $Parallel = 8
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true

if (-not $IsWindows -or $env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
    throw 'Run this script in an x64 MSVC developer shell.'
}
if (-not $env:VULKAN_SDK -or
    -not (Test-Path -LiteralPath (Join-Path $env:VULKAN_SDK 'Include/vulkan/vulkan.h') -PathType Leaf)) {
    throw 'Set VULKAN_SDK to the Vulkan SDK installation root.'
}
$null = Get-Command cmake, ninja, git, rtk

$archives = (Resolve-Path -LiteralPath $ArchiveDirectory).ProviderPath
$patch = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../docs/patches/qtbase-6.12.1-swapchain-acquire.patch')).ProviderPath
$modules = [ordered]@{
    qtbase = 'cd837bb9fd631e20439a04eaa0c2f252f19ad92fdf5adf10229d0fbc2fab2d53'
    qtshadertools = 'f8c5b9c91eca0927198918c537d1b4d515f96dc9a3b178a88a1ff1d2f85c7877'
    qtsvg = '6a7157a9a0556a129ae6582c7fbe57a0d6c0b83083cfcbd38d5d4a93b30c46e1'
    qtdeclarative = '91853e52d7ba958bfd85ea46b5efcf4a3b28b02e7bcd0e7c97a7b797ed6d1ecc'
}
foreach ($module in $modules.Keys) {
    $archive = Join-Path $archives "$module-everywhere-src-6.12.1.tar.xz"
    if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $modules[$module]) {
        throw "SHA-256 mismatch for $archive"
    }
}

$null = New-Item -ItemType Directory -Path $WorkDirectory -Force
$work = (Resolve-Path -LiteralPath $WorkDirectory).ProviderPath
$sources = Join-Path $work 's'
$prefix = Join-Path $work 'sdk'
$null = New-Item -ItemType Directory -Path $sources -Force
$savedPath = $env:PATH
$savedLanguage = $env:VSLANG
$env:PATH = "$(Join-Path $prefix 'bin');$savedPath"
$env:VSLANG = '1033'

function Set-QtBasePatch([string] $Source, [bool] $AlreadyPrepared) {
    # Treat the unpacked sources independently of the enclosing KinetiK Git worktree.
    $savedCeiling = $env:GIT_CEILING_DIRECTORIES
    $env:GIT_CEILING_DIRECTORIES = $sources
    try {
        if (-not $AlreadyPrepared) {
            git -C $Source apply $patch
        }
        git -C $Source apply --reverse --check $patch
    } finally {
        $env:GIT_CEILING_DIRECTORIES = $savedCeiling
    }
}

try {
    $i = 0
    foreach ($module in $modules.Keys) {
        $i++
        $name = "$module-everywhere-src-6.12.1"
        $source = Join-Path $sources $name
        $ready = Join-Path $source '.kinetik-phase1-source'
        $alreadyPrepared = Test-Path -LiteralPath $ready -PathType Leaf
        if (-not $alreadyPrepared) {
            Push-Location -LiteralPath $sources
            try {
                cmake -E tar xf (Join-Path $archives "$name.tar.xz")
            } finally {
                Pop-Location
            }
        }
        if ($module -eq 'qtbase') {
            Set-QtBasePatch $source $alreadyPrepared
        }
        if (-not $alreadyPrepared) {
            Set-Content -LiteralPath $ready -Value $modules[$module] -Encoding utf8
        }

        $build = Join-Path $work "b/$i"
        $options = if ($module -eq 'qtbase') { '-DFEATURE_vulkan=ON' } else { "-DCMAKE_PREFIX_PATH=$prefix" }
        Write-Host "Building $module 6.12.1"
        cmake -S $source -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=$prefix" `
            -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF $options
        rtk err cmake --build $build --target install --parallel $Parallel
    }
} finally {
    $env:PATH = $savedPath
    $env:VSLANG = $savedLanguage
}

Write-Output $prefix
