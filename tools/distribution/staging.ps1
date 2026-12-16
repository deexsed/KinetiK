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
