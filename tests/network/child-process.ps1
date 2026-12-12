# Shared by the UDP prototype and runtime session tests. Only process objects
# returned by Start-NetworkChild belong to the current test.
function Start-NetworkChild([string] $ExecutablePath, [string[]] $Arguments, [string] $Role, [string] $LogDirectory) {
    $start = [Diagnostics.ProcessStartInfo]::new($ExecutablePath)
    foreach ($argument in $Arguments) {
        $start.ArgumentList.Add($argument)
    }
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $child = @{ Role = $Role; Process = $null; Out = $null; Err = $null; CopyOut = $null; CopyErr = $null }
    try {
        foreach ($stream in 'out', 'err') {
            $child[$stream] = [IO.FileStream]::new((Join-Path $LogDirectory "$Role.$stream"),
                [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read, 1)
        }
        $child.Process = [Diagnostics.Process]::Start($start)
        $child.CopyOut = $child.Process.StandardOutput.BaseStream.CopyToAsync($child.Out)
        $child.CopyErr = $child.Process.StandardError.BaseStream.CopyToAsync($child.Err)
        return $child
    } catch {
        Close-NetworkChild $child
        throw
    }
}

function Read-NetworkLog([string] $LogPath) {
    $stream = [IO.FileStream]::new($LogPath, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try {
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8)
        try {
            return $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }
    } finally {
        $stream.Dispose()
    }
}

function Close-NetworkChild($Child) {
    try {
        if ($Child.Process -and -not $Child.Process.HasExited) {
            $Child.Process.Kill()
            if (-not $Child.Process.WaitForExit(5000)) {
                throw "Timed out stopping $($Child.Role)"
            }
        }
        foreach ($copy in $Child.CopyOut, $Child.CopyErr) {
            if ($copy -and -not $copy.Wait(5000)) {
                throw "Timed out draining logs for $($Child.Role)"
            }
        }
    } finally {
        if ($Child.Out) { $Child.Out.Dispose() }
        if ($Child.Err) { $Child.Err.Dispose() }
        if ($Child.Process) { $Child.Process.Dispose() }
    }
}
