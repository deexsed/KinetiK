#Requires -Version 7.3
param(
    [Parameter(Mandatory, Position = 0)]
    [ValidateSet('install', 'build', 'update', 'path', 'explain', 'query')]
    [string] $Command,
    [Parameter(ValueFromRemainingArguments)]
    [string[]] $GraphifyArguments
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$root = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$output = Join-Path $root 'graphify-out'
$graph = Join-Path $output 'graph.json'

function Invoke-Graphify {
    uv tool run --from 'graphifyy==0.9.126' graphify @args
}

$env:GRAPHIFY_BACKEND = 'none'
$env:GRAPHIFY_QUERY_LOG_DISABLE = '1'

Push-Location -LiteralPath $root
try {
    if ($Command -eq 'install') {
        Invoke-Graphify --help | Out-Null
        return
    }
    if ($Command -in 'path', 'explain', 'query') {
        if (-not (Test-Path -LiteralPath $graph -PathType Leaf)) {
            throw 'Run tools/kinetik_graphify.ps1 build first.'
        }
        if ($GraphifyArguments -match '^--graph(=|$)') {
            throw 'Use the KinetiK source graph.'
        }
        Invoke-Graphify $Command @GraphifyArguments --graph $graph
        return
    }
    if ($GraphifyArguments) {
        throw "$Command takes no extra arguments."
    }

    $outputDirectory = New-Item -ItemType Directory -Path $output -Force
    if ($outputDirectory.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'graphify-out must be a directory inside the checkout.'
    }
    $staging = New-Item -ItemType Directory -Path (Join-Path $outputDirectory.FullName ([guid]::NewGuid()))
    try {
        $corpus = Join-Path $staging.FullName 'source'
        $paths = ((git ls-files --cached --others --exclude-standard -z -- apps engine game studio backend contracts tests tools) -join "`n") -split "`0"
        foreach ($relativePath in ($paths | Sort-Object -Unique)) {
            if ($relativePath -cnotmatch '\.(c|cc|cpp|cxx|h|hh|hpp|hxx)$') {
                continue
            }
            $source = Get-Item -LiteralPath $relativePath -ErrorAction SilentlyContinue
            if (-not $source -or $source.LinkType -or $source.PSIsContainer) {
                continue
            }
            $parent = $source.Directory
            while ($parent -and $parent.FullName -ne $root -and -not $parent.LinkType) {
                $parent = $parent.Parent
            }
            if ($parent.FullName -ne $root) {
                continue
            }
            $target = Join-Path $corpus $relativePath
            [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target)) | Out-Null
            Copy-Item -LiteralPath $source.FullName -Destination $target
        }
        if (-not (Test-Path -LiteralPath $corpus -PathType Container)) {
            throw 'No eligible C/C++ sources found.'
        }
        $artifacts = Join-Path $staging.FullName 'graphify-out'
        Invoke-Graphify extract $corpus --code-only --out $staging.FullName --force --max-workers 4
        Set-Content -LiteralPath (Join-Path $artifacts '.graphify_root') -Value $root -NoNewline
        Invoke-Graphify cluster-only $staging.FullName --no-label --no-viz
        foreach ($name in 'GRAPH_REPORT.md', '.graphify_root', 'graph.json') {
            Move-Item -LiteralPath (Join-Path $artifacts $name) -Destination (Join-Path $output $name) -Force
        }
    } finally {
        if ($staging.Parent.FullName -eq $outputDirectory.FullName) {
            Remove-Item -LiteralPath $staging.FullName -Recurse -Force
        }
    }
} finally {
    Pop-Location
}
