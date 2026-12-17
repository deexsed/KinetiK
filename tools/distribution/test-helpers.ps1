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
